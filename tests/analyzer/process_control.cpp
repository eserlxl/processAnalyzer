// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <array>
#include <csignal>
#include <format>
#include <future>
#include <sched.h>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace {

void expectRefused(const ProcessAnalyzer& target, int pid, utils::UtilsError reason) {
    const std::array results{
        target.sendSignal(pid, 0),
        target.setProcessPriority(pid, 0),
        target.setProcessCpuAffinity(pid, CpuSet{{0}}),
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

TEST(SendSignalTest, InvalidSignalReturnsParsingError) {
    const ProcessAnalyzer analyzer;
    ChildProcess child;
    auto result = analyzer.sendSignal(child.pid(), -1);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerParsingError));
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

TEST(ProcessControlGuardTest, RefusesCpusOutsideTheMask) {
    const ProcessAnalyzer analyzer;
    const ChildProcess child;
    for (const auto& cpus : {std::vector<int>{}, {0, -1}, {0, CPU_SETSIZE}}) {
        SCOPED_TRACE(::testing::PrintToString(cpus));
        const auto result = analyzer.setProcessCpuAffinity(child.pid(), CpuSet{cpus});
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
    }
}

TEST(ProcessControlGuardTest, SignalsWithoutPidfd) {
    // The kernel gives no pidfd for the ID of a thread. Signal 0 changes nothing.
    const auto result = std::async(std::launch::async, [] { return ProcessAnalyzer{}.sendSignal(::gettid(), 0); }).get();
    EXPECT_TRUE(result.has_value());
}
