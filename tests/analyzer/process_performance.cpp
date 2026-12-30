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

using namespace process_analyzer;

TEST(SetProcessNiceValueTest, SetsNiceValueOnChild) {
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
    auto result = analyzer.setProcessNiceValue(child.pid(), targetNice);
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
    constexpr int cpuCount = 8192; // the most that Linux can be built for

    MockProc mockProc("mock_proc_affinity_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("affinproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "0-8191").create();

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

// ── getProcessUsage ───────────────────────────────────────────────────────────

TEST(ProcessUsageTest, ReturnsUsageInRangeForSelf) {
    ProcessAnalyzer analyzer("/proc");
    const auto selfPid = static_cast<int>(::getpid());
    auto result = analyzer.getProcessUsage({selfPid}, std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(result->front().pid, selfPid);
    EXPECT_GE(result->front().cpuPercentage, 0.0);
    EXPECT_GE(result->front().readBytesPerSec, 0LL);
    EXPECT_GE(result->front().writeBytesPerSec, 0LL);
}

TEST(ProcessUsageTest, ReturnsUsageForAllPids) {
    ProcessAnalyzer analyzer("/proc");
    auto pids = analyzer.getPids();
    ASSERT_TRUE(pids.has_value());
    auto result = analyzer.getProcessUsage(*pids, std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(result->empty());
    for (const auto& entry : *result) {
        EXPECT_GE(entry.cpuPercentage, 0.0);
        EXPECT_GE(entry.readBytesPerSec, 0LL);
        EXPECT_GE(entry.writeBytesPerSec, 0LL);
    }
}

TEST(ProcessUsageTest, EmptyRequestReturnsEmptyVector) {
    MockProc mockProc("mock_proc_usage_empty_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.getProcessUsage({}, std::chrono::milliseconds(1));
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST(ProcessUsageTest, SkipsNonLeaderThreadId) {
    const std::jthread worker([] {
        const ProcessAnalyzer analyzer("/proc");
        const auto pid = static_cast<int>(::getpid());
        const auto tid = static_cast<int>(currentThreadId());
        ASSERT_NE(tid, pid);

        const auto both = analyzer.getProcessUsage({tid, pid}, std::chrono::milliseconds(1));
        ASSERT_TRUE(both.has_value()) << both.error().message();
        ASSERT_EQ(both->size(), 1U);
        EXPECT_EQ(both->front().pid, pid);

        const auto threadOnly = analyzer.getProcessUsage({tid}, std::chrono::milliseconds(1));
        ASSERT_TRUE(threadOnly.has_value()) << threadOnly.error().message();
        EXPECT_TRUE(threadOnly->empty());
    });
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

TEST_F(UsageSamplingTest, ReusedPidIsSkipped) {
    const ProcessAnalyzer analyzer(mockRootPath);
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

    for (const auto mode : {ProcessUsageMode::cpu, ProcessUsageMode::diskIo, ProcessUsageMode::cpuAndIo}) {
        const auto usages = sample([&] {
            return analyzer.getProcessUsage({samplePid, laterPid}, sampleWait, mode);
        }).value();
        ASSERT_EQ(usages.size(), 1U);
        EXPECT_EQ(usages.front().pid, laterPid);
    }
}

TEST_F(UsageSamplingTest, ReportsProcDirectoryErrorsForNonEmptyRequests) {
    const ProcessAnalyzer missing(mockRootPath / "absent");
    const auto emptyMissing = missing.getProcessUsage({}, sampleWait);
    ASSERT_TRUE(emptyMissing);
    EXPECT_TRUE(emptyMissing->empty());

    const auto missingResult = missing.getProcessUsage({samplePid}, sampleWait);
    ASSERT_FALSE(missingResult);
    EXPECT_EQ(missingResult.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    mockProc->createFileAt("not_a_dir", "x");
    const auto fileResult = ProcessAnalyzer(mockRootPath / "not_a_dir").getProcessUsage({samplePid}, sampleWait);
    ASSERT_FALSE(fileResult);
    EXPECT_EQ(fileResult.error(), std::errc::not_a_directory);

    if (::geteuid() != 0) {
        mockProc->createDirectoryAt("locked");
        const ScopedPermissionsGuard guard(mockRootPath / "locked", fs::perms::none);
        const auto deniedResult = ProcessAnalyzer(mockRootPath / "locked").getProcessUsage({samplePid}, sampleWait);
        ASSERT_FALSE(deniedResult);
        EXPECT_EQ(deniedResult.error(), utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
    }
}

TEST_F(UsageSamplingTest, SkipsProcessesThatEndedBeforeTheSample) {
    const ProcessAnalyzer analyzer(mockRootPath);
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

TEST_F(UsageSamplingTest, KeepsLaterProcessesWhenOneExitsBetweenSamples) {
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr int endedPid = samplePid + 1;
    constexpr int laterPid = samplePid + 2;
    for (const int pid : {samplePid, endedPid, laterPid}) mockProc->buildProcess(pid).create();
    const auto dir = mockRootPath / std::to_string(laterPid);
    fs::copy_file(dir / "stat", dir / "next");
    const auto usages = sampleWithChange(dir / "stat", [&] {
        fs::rename(mockRootPath / std::to_string(endedPid), mockRootPath / "ended");
        fs::rename(dir / "next", dir / "stat");
    }, [&] { return analyzer.getProcessUsage({samplePid, endedPid, laterPid}, sampleWait); });

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    EXPECT_EQ(usages->front().pid, samplePid);
    EXPECT_EQ(usages->back().pid, laterPid);
}

TEST_F(UsageSamplingTest, ReportsDescriptorExhaustionOnSecondScan) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(samplePid).withIoStats({.readBytes = 1}).create();
    const auto io = mockRootPath / std::to_string(samplePid) / "io";
    EXPECT_EXIT({
        const auto usage = sampleWithChange(io, [] {
            const rlimit none{};
            if (::setrlimit(RLIMIT_NOFILE, &none) != 0) ::_exit(EXIT_FAILURE);
        }, [&] { return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::diskIo); });
        ::_exit(usage == std::unexpected(std::errc::too_many_files_open) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(UsageSamplingTest, UnchangedUserAndKernelTicksGiveZeroCpuUsage) {
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr int otherPid = samplePid + 1;
    mockProc->createStat(samplePid, {.pid = samplePid, .comm = "worker", .utime = 2, .stime = 1});
    mockProc->createStat(otherPid, {.pid = otherPid, .comm = "other", .utime = 1, .stime = 2});

    const auto usages = analyzer.getProcessUsage({samplePid, otherPid}, sampleWait, ProcessUsageMode::cpu);
    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    for (const auto& usage : *usages) {
        EXPECT_EQ(usage.cpuPercentage, 0.0) << usage.pid;
    }
}

TEST_F(UsageSamplingTest, CpuAndIoUseTheTimeBetweenTheirOwnReads) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createFileAt("stat", "cpu  0 0 0 0\ncpu0 0 0 0 0\ncpu10 0 0 0 0\n"); // Multiple CPUs do not divide a process's share.
    constexpr int firstPid = samplePid - 1;
    mockProc->buildProcess(firstPid).withIoStats({.readBytes = 1}).create();
    MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker", .starttime = 4320000045}; // After 500 days.
    const auto firstStat = stat.toString();
    stat.utime += 1;
    stat.stime += 2;
    mockProc->createProcFile(samplePid, "stat.next", stat.toString());
    constexpr unsigned long bytes = 10000;
    constexpr unsigned long long firstBytes = 0xFFFF'F000; // The second count needs more than 32 bits.
    mockProc->createIo(samplePid, {.readBytes = firstBytes, .writeBytes = firstBytes});

    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto nextIo = dir / "io.next";
    ASSERT_EQ(::mkfifo((dir / "stat").c_str(), 0600), 0);
    ASSERT_EQ(::mkfifo(nextIo.c_str(), 0600), 0);
    using Clock = std::chrono::steady_clock;
    constexpr std::chrono::milliseconds firstDelay{20};
    Clock::time_point firstIo;
    std::chrono::duration<double> maxCpuTime{};
    std::jthread writer([&] {
        // The first PID already has both counters when the second PID starts its sample.
        std::ofstream first(dir / "stat");
        std::this_thread::sleep_for(firstDelay);
        const auto start = Clock::now();
        first << firstStat;
        first.close();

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
    }, [&] { return analyzer.getProcessUsage({firstPid, samplePid}, sampleWait); });
    writer.join();
    const std::chrono::duration<double> maxIoTime = Clock::now() - firstIo;

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    const auto& usage = usages->back();
    EXPECT_EQ(usage.pid, samplePid);
    EXPECT_EQ(usage.startTimeTicks, stat.starttime);
    const auto ticks = ProcessAnalyzer::getSystemClockTicksPerSecond().value();
    const double percentPerTick = 100.0 / static_cast<double>(ticks);
    EXPECT_GE(usage.cpuPercentage, 3 * percentPerTick / maxCpuTime.count());
    EXPECT_LE(usage.cpuPercentage, 3 * percentPerTick / std::chrono::duration<double>(firstDelay).count());
    ASSERT_TRUE(usage.ioAvailable);
    EXPECT_GE(usage.readBytesPerSec, static_cast<long long>(bytes / maxIoTime.count()));
    EXPECT_LE(usage.readBytesPerSec, bytes / (2 * maxCpuTime.count()));
    EXPECT_EQ(usage.writeBytesPerSec, usage.readBytesPerSec);
}

TEST_F(UsageSamplingTest, FallingCountersGiveZeroAndLargeRatesStayNonNegative) {
    const ProcessAnalyzer analyzer(mockRootPath);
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

TEST_F(UsageSamplingTest, CpuShareIsPerCoreWithoutUpperLimitAndSkipsSystemStat) {
    const ProcessAnalyzer analyzer(mockRootPath);
    const auto dir = mockRootPath / std::to_string(samplePid);
    const auto sample = [&](auto read) {
        MockProc::ProcStatData stat{.pid = samplePid, .comm = "worker"};
        mockProc->createStat(samplePid, stat);
        constexpr unsigned long hoursOfTicks = 1'000'000;
        stat.utime = hoursOfTicks;
        mockProc->createProcFile(samplePid, "next", stat.toString());
        return sampleWithChange(dir / "stat", [&] { fs::rename(dir / "next", dir / "stat"); }, read);
    };
    const auto cpu = sample([&] {
        return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::cpu);
    });
    ASSERT_TRUE(cpu) << cpu.error().message();
    ASSERT_EQ(cpu->size(), 1U);
    EXPECT_EQ(cpu->front().pid, samplePid);
    EXPECT_GT(cpu->front().cpuPercentage, 400.0);

    if (::geteuid() != 0) {
        mockProc->createFileAt("stat", "cpu 0 0 0 0\n");
        const ScopedPermissionsGuard hiddenStat(mockRootPath / "stat", fs::perms::none);
        const auto withHiddenStat = sample([&] {
            return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::cpu);
        });
        ASSERT_TRUE(withHiddenStat) << withHiddenStat.error().message();
        ASSERT_EQ(withHiddenStat->size(), 1U);
        EXPECT_GT(withHiddenStat->front().cpuPercentage, 400.0);
    }

    const auto disk = sample([&] {
        return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::diskIo);
    });
    ASSERT_TRUE(disk);
    ASSERT_EQ(disk->size(), 1U);
    EXPECT_EQ(disk->front().cpuPercentage, 0.0);
}

TEST_F(UsageSamplingTest, DiskUsageReportsReadsAndWritesSeparately) {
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

    const auto disk = sample([&] {
        return analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::diskIo);
    });
    ASSERT_TRUE(disk);
    ASSERT_EQ(disk->size(), 1U);
    EXPECT_TRUE(disk->front().ioAvailable);
    EXPECT_GT(disk->front().readBytesPerSec, 0);
    EXPECT_GT(disk->front().writeBytesPerSec, disk->front().readBytesPerSec);

    const auto cpu = analyzer.getProcessUsage({samplePid}, sampleWait, ProcessUsageMode::cpu);
    ASSERT_TRUE(cpu);
    ASSERT_EQ(cpu->size(), 1U);
    EXPECT_FALSE(cpu->front().ioAvailable); // This mode does not read the counters.

    constexpr std::chrono::milliseconds longWait{20};
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(analyzer.getProcessUsage({samplePid}, longWait, ProcessUsageMode::diskIo));
    EXPECT_GE(std::chrono::steady_clock::now() - start, longWait);
}

TEST_F(UsageSamplingTest, IoReadableOnlyOnSecondReadIsUnavailable) {
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr int helperPid = samplePid + 1;
    mockProc->buildProcess(samplePid).create();
    mockProc->buildProcess(helperPid).create();
    const auto helperDir = mockRootPath / std::to_string(helperPid);
    fs::copy_file(helperDir / "stat", helperDir / "next");
    // Reading helperPid's stat falls between samplePid's first and second I/O reads.
    const auto usages = sampleWithChange(helperDir / "stat", [&] {
        fs::rename(helperDir / "next", helperDir / "stat");
        mockProc->createIo(samplePid, {.readBytes = 1, .writeBytes = 2});
    }, [&] { return analyzer.getProcessUsage({samplePid, helperPid}, sampleWait); });

    ASSERT_TRUE(usages);
    ASSERT_EQ(usages->size(), 2U);
    EXPECT_EQ(usages->front().pid, samplePid);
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
