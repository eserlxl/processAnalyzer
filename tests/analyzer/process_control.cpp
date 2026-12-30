// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <format>
#include <fstream>
#include <sched.h>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {

void expectRefused(const ProcessAnalyzer& target, int pid, utils::UtilsError reason,
                   const CpuSet& affinity = CpuSet{{0}}) {
    const std::array results{
        target.sendSignal(pid, 0),
        target.setProcessNiceValue(pid, 0),
        target.setProcessCpuAffinity(pid, affinity),
    };
    for (const auto& result : results) {
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(reason));
    }
}

// The first deadly signal decides the exit status, so SIGKILL comes back only when nothing was sent before.
int firstDeadlySignal(const ChildProcess& child) {
    int status = 0;
    EXPECT_EQ(::kill(child.pid(), SIGKILL), 0);
    EXPECT_EQ(::waitpid(child.pid(), &status, 0), child.pid());
    return WIFSIGNALED(status) ? WTERMSIG(status) : 0;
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
    for (const auto& outer : {std::string("4999999"), number, number + "0"}) {
        mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{0}\nNStgid:\t{0}\t{1}\n", outer, number));
        expectRefused(foreign, child.pid(), utils::UtilsError::invalidArgument);
    }

    // A kernel without PID namespaces does not have the last line.
    mockProc.createFileAt("self/status", "Name:\ttest\nTgid:\t" + number + "\n");
    EXPECT_TRUE(foreign.sendSignal(child.pid(), 0).has_value());
}

TEST(ProcessControlGuardTest, RefusesTargetWithUnreadableStatus) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read locked files";
    const ChildProcess child;
    MockProc mockProc("mock_proc_control_locked");
    mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{}\n", ::getpid()));
    mockProc.buildProcess(child.pid()).create();
    const auto status = fs::path(mockProc.getPath()) / std::to_string(child.pid()) / "status";
    const ScopedPermissionsGuard locked(status, fs::perms::none);
    // Nothing tells whether this number belongs to a thread.
    expectRefused(ProcessAnalyzer(mockProc.getPath()), child.pid(), utils::UtilsError::permissionDenied);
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
bool hasPidfd() {
    return utils::ScopedFd(static_cast<int>(::syscall(SYS_pidfd_open, ::getpid(), 0U))).get() >= 0;
}

TEST(ProcessControlGuardTest, OpensThePidfdBeforeItChecksTheTarget) {
    if (!hasPidfd()) GTEST_SKIP() << "pidfd_open is unavailable.";
    const ChildProcess child;
    MockProc mockProc("mock_proc_control_order");
    mockProc.createDirectoryAt(std::to_string(child.pid()));
    const auto status = fs::path(mockProc.getPath()) / std::to_string(child.pid()) / "status";
    ASSERT_EQ(::mkfifo(status.c_str(), S_IRUSR | S_IWUSR), 0);
    EXPECT_EXIT({
        mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{}\n", ::getpid()));
        std::thread([&] {
            std::ofstream file(status); // This waits until the check reads the file.
            const rlimit none{};
            ::setrlimit(RLIMIT_NOFILE, &none); // It is too late to open a descriptor now.
            file << std::format("Name:\ttest\nTgid:\t{}\n", child.pid());
        }).detach(); // It would wait for ever if nothing read the file.
        ::_exit(ProcessAnalyzer(mockProc.getPath()).sendSignal(child.pid(), 0) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(ProcessControlGuardTest, SendsByNumberOnlyWithoutPidfd) {
    if (!hasPidfd() || !canRefuseSystemCalls()) GTEST_SKIP() << "pidfd_open or a system call filter is unavailable.";
    const ProcessAnalyzer analyzer;
    // The descriptor needs no kill(). An old kernel and the filter of some containers leave nothing but kill().
    for (const auto& [call, error] : std::to_array<std::pair<unsigned, unsigned>>({
             {SYS_kill, EPERM}, {SYS_pidfd_open, ENOSYS}, {SYS_pidfd_open, EPERM},
         })) {
        SCOPED_TRACE(std::format("system call {}, error {}", call, error));
        const ChildProcess child;
        EXPECT_EXIT({
            if (!refuseSystemCalls({call}, error)) ::_exit(2);
            ::_exit(analyzer.sendSignal(child.pid(), SIGTERM) ? EXIT_SUCCESS : EXIT_FAILURE);
        }, testing::ExitedWithCode(EXIT_SUCCESS), "");
        EXPECT_EQ(firstDeadlySignal(child), SIGTERM);
    }
    // Any other error is reported, and nothing is sent. Linux before 6.9 answers EINVAL for a thread.
    const ChildProcess child;
    for (const auto& [error, expected] : std::to_array<std::pair<unsigned, std::error_code>>({
             {ENOMEM, std::make_error_code(std::errc::not_enough_memory)},
             {EINVAL, utils::make_error_code(utils::UtilsError::analyzerProcessNotFound)},
         })) {
        SCOPED_TRACE(expected.message());
        EXPECT_EXIT({
            if (!refuseSystemCalls({SYS_pidfd_open}, error)) ::_exit(2);
            const auto result = analyzer.sendSignal(child.pid(), SIGTERM);
            ::_exit(!result && result.error() == expected ? EXIT_SUCCESS : EXIT_FAILURE);
        }, testing::ExitedWithCode(EXIT_SUCCESS), "");
    }
    EXPECT_EQ(firstDeadlySignal(child), SIGKILL);
}

TEST(ProcessControlGuardTest, SendsWithStandardInputClosed) {
    if (!hasPidfd()) GTEST_SKIP() << "pidfd_open is unavailable.";
    const ProcessAnalyzer analyzer;
    const ChildProcess child;
    EXPECT_EXIT({
        ::close(STDIN_FILENO); // The descriptor of the process gets the number 0.
        errno = ENOENT;
        ::_exit(analyzer.sendSignal(child.pid(), SIGTERM) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
    EXPECT_EQ(firstDeadlySignal(child), SIGTERM);
}

TEST(ProcessControlGuardTest, SendsNothingByNumberWhenTheKernelRefusesThePidfd) {
    if (!hasPidfd()) GTEST_SKIP() << "pidfd_open is unavailable.";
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

TEST(ProcessControlGuardTest, ReportsRefusedPriority) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed.";
    const ProcessAnalyzer analyzer;
    const ChildProcess child;
    EXPECT_EXIT({
        if (!refuseSystemCalls({SYS_setpriority}, EACCES)) ::_exit(2);
        const auto result = analyzer.setProcessNiceValue(child.pid(), 0);
        ::_exit(!result && result.error() == utils::UtilsError::analyzerPermissionDenied ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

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
