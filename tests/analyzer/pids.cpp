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
#include <climits>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <sys/inotify.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {
constexpr int kPidA = 101;
constexpr int kPidB = 202;
constexpr int kPidC = 303;
} // namespace

TEST(PidsTest, ReturnsPidListFromMockProc) {
    MockProc mockProc("mock_proc_pids_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("alpha").withParent(1).create();
    mockProc.buildProcess(kPidB).withName("beta").withParent(1).create();
    mockProc.buildProcess(kPidC).withName("gamma").withParent(1).create();

    auto result = analyzer.getPids();
    ASSERT_TRUE(result.has_value());

    auto pids = result.value();
    std::ranges::sort(pids);
    EXPECT_EQ(pids, (std::vector<int>{kPidA, kPidB, kPidC}));
}

TEST(PidsTest, ReturnsFileNotFoundWhenProcPathAbsent) {
    MockProc mockProc("mock_proc_missing_root");
    ProcessAnalyzer analyzer(std::filesystem::path(mockProc.getPath()) / "missing");

    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::fileNotFound));
}

TEST(PidsTest, ReportsNotADirectoryForFile) {
    MockProc mockProc("mock_proc_pids_not_a_dir");
    mockProc.createFileAt("not_a_dir", "x");
    const std::filesystem::path filePath =
        std::filesystem::path(mockProc.getPath()) / "not_a_dir";
    ProcessAnalyzer analyzer(filePath);

    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), std::errc::not_a_directory);
}

TEST(PidsTest, ListsPositivePidDirectoriesInAscendingOrder) {
    MockProc mockProc("mock_proc_numeric_pids");
    mockProc.createDirectoryAt("202");
    mockProc.createDirectoryAt("101");
    mockProc.createDirectoryAt("0");
    mockProc.createDirectoryAt("-1");
    mockProc.createDirectoryAt("123abc");
    mockProc.createDirectoryAt("999999999999999999999");
    mockProc.createFileAt("303", "x");
    mockProc.createSymlinkAt("404", "missing");
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getPids();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (std::vector<int>{kPidA, kPidB}));
}

TEST(LockedProcTest, ProcRootUnderLockedParentReturnsPermissionDenied) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    MockProc mockProc("mock_proc_locked_root");
    const auto parent = std::filesystem::path(mockProc.getPath()) / "locked";
    mockProc.createDirectoryAt("locked/proc");
    std::filesystem::permissions(parent, std::filesystem::perms::none);
    ProcessAnalyzer analyzer(parent / "proc");

    const auto denied = utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), denied);

    auto details = analyzer.getProcessDetails(kPidA);
    ASSERT_FALSE(details.has_value());
    EXPECT_EQ(details.error(), denied);

    auto stream = analyzer.streamPids();
    EXPECT_TRUE(stream.begin() == stream.end());
}

TEST(ProcRootErrorTest, PidFunctionsReportProcDirectoryErrorInsteadOfProcessNotFound) {
    // Above Linux's PID_MAX_LIMIT so control calls can never target a real process.
    constexpr int pid = 5000000;
    const auto expectAllFailWith = [](const ProcessAnalyzer& analyzer, const std::error_code& expected) {
        const auto check = [&](const auto& result, const char* call) {
            ASSERT_FALSE(result.has_value()) << call;
            EXPECT_EQ(result.error(), expected) << call << ": got " << result.error().message();
        };
        check(analyzer.getProcessDetails(pid), "getProcessDetails");
        check(analyzer.getParentProcess(pid), "getParentProcess");
        check(analyzer.getChildProcesses(pid), "getChildProcesses");
        check(analyzer.getAllDescendantProcesses(pid), "getAllDescendantProcesses");
        check(analyzer.getProcessThreads(pid), "getProcessThreads");
        check(analyzer.getProcessEnvironment(pid), "getProcessEnvironment");
        check(analyzer.getProcessMemoryMaps(pid), "getProcessMemoryMaps");
        check(analyzer.getProcessResourceLimits(pid), "getProcessResourceLimits");
        check(analyzer.getProcessCgroupInfo(pid), "getProcessCgroupInfo");
        check(analyzer.getProcessOpenFileDetails(pid), "getProcessOpenFileDetails");
        check(analyzer.getNetworkConnections(pid), "getNetworkConnections");
        check(analyzer.getProcessCpuAffinity(pid), "getProcessCpuAffinity");
        check(analyzer.sendSignal(pid, 0), "sendSignal");
        check(analyzer.setProcessNiceValue(pid, 0), "setProcessNiceValue");
        check(analyzer.setProcessCpuAffinity(pid, CpuSet{{0}}), "setProcessCpuAffinity");
    };

    MockProc mockProc("mock_proc_pid_root_errors");
    const std::filesystem::path root = mockProc.getPath();

    {
        SCOPED_TRACE("missing proc directory");
        expectAllFailWith(ProcessAnalyzer(root / "absent"),
                          utils::make_error_code(utils::UtilsError::fileNotFound));
    }
    {
        SCOPED_TRACE("regular file as proc directory");
        mockProc.createFileAt("regular_file", "x");
        expectAllFailWith(ProcessAnalyzer(root / "regular_file"),
                          utils::make_error_code(utils::UtilsError::notADirectory));
    }
    if (::geteuid() != 0) {
        for (const auto& [name, perms] : {
                 std::pair{"locked", std::filesystem::perms::none},
                 std::pair{"exec_only", std::filesystem::perms::owner_exec},
             }) {
            SCOPED_TRACE(name);
            mockProc.createDirectoryAt(name);
            const ScopedPermissionsGuard guard(root / name, perms);
            expectAllFailWith(ProcessAnalyzer(root / name),
                              utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
        }
    }
}

// This is the answer of the kernel with hidepid=1.
TEST(ProcRootErrorTest, ForbiddenProcessDirectoryGivesPermissionDenied) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed.";
    MockProc mockProc("mock_proc_forbidden_process");
    mockProc.buildProcess(kPidA).create();
    const ProcessAnalyzer analyzer(mockProc.getPath());
    std::vector<unsigned> calls{SYS_openat};
#ifdef SYS_open
    calls.push_back(SYS_open);
#endif
    EXPECT_EXIT({
        if (!refuseSystemCalls(calls, EPERM)) ::_exit(2);
        const auto details = analyzer.getProcessDetails(kPidA);
        ::_exit(!details && details.error() == utils::UtilsError::analyzerPermissionDenied ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST(ProcRootErrorTest, NormalProcessLookupDoesNotOpenProcDirectory) {
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";

    MockProc mockProc("mock_proc_normal_lookup_no_root_open");
    mockProc.buildProcess(kPidA).withName("parent").withParent(0).create();
    mockProc.buildProcess(kPidB).withName("child").withParent(kPidA)
        .withFd(3, "pipe:[12345]").create();
    const ProcessAnalyzer analyzer(mockProc.getPath());
    ASSERT_GE(::inotify_add_watch(events.get(), analyzer.getProcPath().c_str(), IN_OPEN), 0);

    constexpr std::size_t bufSize = (sizeof(inotify_event) + NAME_MAX + 1) * 8;
    alignas(inotify_event) std::array<char, bufSize> buffer{};
    int rootOpens = 1;
    // A program that searches the temporary folder opens this one as well.
    for (int attempts = 5; rootOpens != 0 && attempts > 0; --attempts) {
        ASSERT_TRUE(analyzer.getProcessDetails(kPidB).has_value());
        ASSERT_TRUE(analyzer.getParentProcess(kPidB).has_value());
        ASSERT_TRUE(analyzer.getProcessOpenFileDetails(kPidB).has_value());
        ASSERT_TRUE(analyzer.getNetworkConnections(kPidB).has_value());

        rootOpens = 0;
        while (true) {
            const ssize_t bytesRead = ::read(events.get(), buffer.data(), buffer.size());
            if (bytesRead < 0) {
                ASSERT_EQ(errno, EAGAIN);
                break;
            }
            std::size_t offset = 0;
            while (std::cmp_less(offset, bytesRead)) {
                inotify_event event{};
                std::memcpy(&event, buffer.data() + offset, sizeof(event));
                if (event.len == 0) ++rootOpens;
                offset += sizeof(event) + event.len;
            }
        }
    }
    EXPECT_EQ(rootOpens, 0);
}
