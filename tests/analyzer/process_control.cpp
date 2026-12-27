// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <sched.h>
#include <string>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <vector>

namespace {

void expectRefused(const ProcessAnalyzer& target, int pid, utils::UtilsError reason,
                   const CpuSet& affinity = CpuSet{{0}}) {
    const std::array results{
        target.sendSignal(pid, 0),
        target.setProcessPriority(pid, 0),
        target.setProcessCpuAffinity(pid, affinity),
    };
    for (const auto& result : results) {
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(reason));
    }
}

} // namespace

TEST(SendSignalTest, SignalsChildWithSurvivableAndTerminatingSignals) {
    const ProcessAnalyzer analyzer;
    ChildProcess child;

    auto contResult = analyzer.sendSignal(child.pid(), SIGCONT);
    ASSERT_TRUE(contResult.has_value()) << contResult.error().message();

    int status = 0;
    EXPECT_EQ(::waitpid(child.pid(), &status, WNOHANG), 0);

    auto termResult = analyzer.sendSignal(child.pid(), SIGTERM);
    ASSERT_TRUE(termResult.has_value()) << termResult.error().message();

    ASSERT_EQ(::waitpid(child.pid(), &status, 0), child.pid());
    EXPECT_TRUE(WIFSIGNALED(status));
    EXPECT_EQ(WTERMSIG(status), SIGTERM);
}

TEST(SendSignalTest, InvalidSignalReturnsInvalidArgument) {
    const ProcessAnalyzer analyzer;
    ChildProcess child;
    auto result = analyzer.sendSignal(child.pid(), -1);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(ProcessControlGuardTest, RefusesPidsWithoutProcess) {
    const ProcessAnalyzer analyzer;
    expectRefused(analyzer, 0, utils::UtilsError::invalidArgument);
    expectRefused(analyzer, -1, utils::UtilsError::invalidArgument);
    constexpr int abovePidLimit = 5000000; // no kernel gives a PID above 4194304
    expectRefused(analyzer, abovePidLimit, utils::UtilsError::analyzerProcessNotFound);
}

TEST(ProcessControlGuardTest, RefusesProcTreeOfAnotherNamespace) {
    const ChildProcess child;
    MockProc mockProc("mock_proc_control_guard");
    mockProc.buildProcess(child.pid()).create();
    const ProcessAnalyzer foreign(mockProc.getPath());
    expectRefused(foreign, child.pid(), utils::UtilsError::invalidArgument);

    // The mount of an outer namespace: this process has another number there, or the same one by chance.
    const auto number = std::to_string(::getpid());
    for (const auto& outer : {std::string("4999999"), number}) {
        mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{0}\nNStgid:\t{0}\t{1}\n", outer, number));
        expectRefused(foreign, child.pid(), utils::UtilsError::invalidArgument);
    }

    // A kernel without PID namespaces does not have the last line.
    mockProc.createFileAt("self/status", "Name:\ttest\nTgid:\t" + number + "\n");
    EXPECT_TRUE(foreign.sendSignal(child.pid(), 0).has_value());
}

TEST(ProcessControlGuardTest, RefusesInvalidCpuLists) {
    const ProcessAnalyzer analyzer;
    const ChildProcess child;
    std::vector<std::vector<int>> invalidLists{{}, {0, -1}, {0, CPU_SETSIZE}};
    constexpr int lastCpu = CPU_SETSIZE - 1;
    const auto online = analyzer.getPerCpuUsage(std::chrono::milliseconds(0)).value();
    if (!std::ranges::contains(online.cpuUsages, lastCpu, &SingleCpuUsage::cpuId)) {
        invalidLists.push_back({lastCpu});
    }
    for (const auto& cpus : invalidLists) {
        SCOPED_TRACE(::testing::PrintToString(cpus));
        const auto result = analyzer.setProcessCpuAffinity(child.pid(), CpuSet{cpus});
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }
}

TEST(ProcessControlGuardTest, RefusesThreadId) {
    const std::jthread worker([] {
        const ProcessAnalyzer analyzer;
        const auto tid = currentThreadId();
        const auto affinity = analyzer.getProcessCpuAffinity(tid);
        ASSERT_TRUE(affinity.has_value());
        expectRefused(analyzer, tid, utils::UtilsError::analyzerProcessNotFound, *affinity);
    });
}

#ifdef SYS_pidfd_open
TEST(ProcessControlGuardTest, SendsNothingByNumberWhenTheKernelRefusesThePidfd) {
    if (utils::ScopedFd(static_cast<int>(::syscall(SYS_pidfd_open, ::getpid(), 0U))).get() < 0) {
        GTEST_SKIP() << "pidfd_open is unavailable.";
    }
    const std::jthread worker([] {
        // Without a Tgid line, only the kernel knows that this number is a thread.
        const auto tid = currentThreadId();
        MockProc mockProc("mock_proc_control_thread");
        mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{}\n", ::getpid()));
        mockProc.createFileAt(std::format("{}/status", tid), "Name:\ttest\n");
        const auto result = ProcessAnalyzer(mockProc.getPath()).sendSignal(tid, 0);
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    });
}
#endif

TEST(ProcessControlGuardTest, ReportsTooManyOpenFiles) {
    const ProcessAnalyzer analyzer;
    const ChildProcess child;
    EXPECT_EXIT({
        const rlimit none{};
        ::setrlimit(RLIMIT_NOFILE, &none);
        const auto result = analyzer.sendSignal(child.pid(), 0);
        ::_exit(!result && result.error() == std::errc::too_many_files_open ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}
