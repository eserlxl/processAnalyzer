// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <cerrno>
#include <filesystem>
#include <memory>
#include <sched.h>
#include <sys/resource.h>
#include <unistd.h>

class SetProcessPriorityTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    SetProcessPriorityTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_perf_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath("/proc");
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(SetProcessPriorityTest, SetsPriorityOnChild) {
    ChildProcess child;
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

TEST_F(SetProcessPriorityTest, NonexistentPidReturnsError) {
    analyzer.setProcPath(mockProc->getPath());
    constexpr int kAbsentPid = 99999;
    auto result = analyzer.setProcessPriority(kAbsentPid, 0);
    EXPECT_FALSE(result.has_value());
}

// ── getProcessCpuAffinity ────────────────────────────────────────────────────

TEST(GetProcessCpuAffinityTest, ParsesRange) {
    constexpr int kPid = 5500;

    MockProc mockProc("mock_proc_affinity_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("affinproc").withParent(1)
        .withStatusField("Cpus_allowed_list", "0-3").create();

    auto result = analyzer.getProcessCpuAffinity(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cpus, (std::vector<int>{0, 1, 2, 3}));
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

TEST(SetProcessCpuAffinityTest, SetsChildAffinityToAllowedCpu) {
    ChildProcess child;
    cpu_set_t allowedMask;
    CPU_ZERO(&allowedMask);
    ASSERT_EQ(::sched_getaffinity(child.pid(), sizeof(allowedMask), &allowedMask), 0);

    int targetCpu = -1;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (CPU_ISSET(static_cast<size_t>(cpu), &allowedMask) != 0) {
            targetCpu = cpu;
            break;
        }
    }
    ASSERT_GE(targetCpu, 0) << "No allowed CPU found in sched_getaffinity mask";

    ProcessAnalyzer analyzer("/proc");
    CpuSet affinity;
    affinity.cpus.push_back(targetCpu);

    auto result = analyzer.setProcessCpuAffinity(child.pid(), affinity);
    if (!result.has_value() &&
        result.error() == utils::make_error_code(utils::UtilsError::analyzerPermissionDenied)) {
        GTEST_SKIP() << "sched_setaffinity not permitted in this environment";
    }
    ASSERT_TRUE(result.has_value()) << result.error().message();

    cpu_set_t actualMask;
    CPU_ZERO(&actualMask);
    ASSERT_EQ(::sched_getaffinity(child.pid(), sizeof(actualMask), &actualMask), 0);
    EXPECT_EQ(CPU_COUNT(&actualMask), 1);
    EXPECT_NE(CPU_ISSET(static_cast<size_t>(targetCpu), &actualMask), 0);
}

TEST(SetProcessCpuAffinityTest, NonexistentPidReturnsError) {
    MockProc mockProc("mock_proc_setaffinity_absent_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    constexpr int kAbsentPid = 99999;
    CpuSet affinity;
    affinity.cpus.push_back(0);
    auto result = analyzer.setProcessCpuAffinity(kAbsentPid, affinity);
    EXPECT_FALSE(result.has_value());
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
