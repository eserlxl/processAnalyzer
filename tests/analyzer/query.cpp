// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/process_model.h"
#include "cli/args.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h" // For MockProc

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <ranges>
#include <regex>
#include <set>
#include <stdexcept>
#include <string>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

// Test suite for ProcessAnalyzer::queryProcesses (filtering + sorting).
class QueryProcessesTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_query_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    // Named so the fixture data reads clearly and avoids magic-number literals.
    static constexpr pid_t kPidAlphaA = 10;
    static constexpr pid_t kPidBravo = 20;
    static constexpr pid_t kPidAlphaB = 30;
    static constexpr pid_t kPidCharlie = 40;
    static constexpr pid_t kPidAbsent = 50;
    static constexpr pid_t kRootPpid = 1;
    static constexpr pid_t kCharliePpid = 2;

    void SetUp() override {
        // Two processes share the name "alpha" (different pids) so a descending
        // sort by name exercises the equal-key path that a strict-weak-ordering
        // violation in the comparator would corrupt.
        mockProc->buildProcess(kPidAlphaA).withName("alpha").withParent(kRootPpid).create();
        mockProc->buildProcess(kPidBravo).withName("bravo").withParent(kRootPpid).create();
        mockProc->buildProcess(kPidAlphaB).withName("alpha").withParent(kRootPpid).create();

        MockProc::ProcStatData sleeping;
        sleeping.state = 'S';
        mockProc->buildProcess(kPidCharlie).withName("charlie").withParent(kCharliePpid).withStat(sleeping).create();
    }

    static std::vector<std::string> names(const std::vector<ProcessInfo>& procs) {
        std::vector<std::string> out;
        out.reserve(procs.size());
        for (const auto& p : procs) {
            out.push_back(p.name);
        }
        return out;
    }
};

namespace {

std::vector<pid_t> pids(const std::vector<ProcessInfo>& procs) {
    std::vector<pid_t> out;
    out.reserve(procs.size());
    for (const auto& p : procs) {
        out.push_back(p.pid);
    }
    return out;
}

} // namespace

// Regression guard for the descending-sort strict-weak-ordering fix: the
// comparator must order by key (swapping operands for descending) rather than
// negating, so equal-named elements are preserved and correctly ordered.
TEST_F(QueryProcessesTest, SortDescendingByNameWithEqualKeys) {
    ProcessFilter filter;
    auto result = analyzer.queryProcesses(filter, ProcessSortField::name, SortOrder::desc);
    ASSERT_TRUE(result.has_value());
    const auto& procs = result.value();
    ASSERT_EQ(procs.size(), 4U);
    EXPECT_EQ(names(procs), (std::vector<std::string>{"charlie", "bravo", "alpha", "alpha"}));

    // Both equal-named processes survive the sort.
    auto sortedPids = pids(procs);
    EXPECT_NE(std::ranges::find(sortedPids, kPidAlphaA), sortedPids.end());
    EXPECT_NE(std::ranges::find(sortedPids, kPidAlphaB), sortedPids.end());
}

TEST_F(QueryProcessesTest, FilterByNameContains) {
    ProcessFilter filter;
    filter.nameContains = "alpha";
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(result.value()), (std::vector<pid_t>{kPidAlphaA, kPidAlphaB}));
}

TEST_F(QueryProcessesTest, OpenFileFiltersRequireOneTarget) {
    mockProc->createFdDir(kPidAlphaA, {{0, "/mnt/backup/log (deleted)"}, {3, "pipe:[45]"}});
    mockProc->createFdDir(kPidBravo, {{4, "/mnt/backup/log"}, {5, "/tmp/log (deleted)"}});
    mockProc->createFdDir(kPidAlphaB, {});
    mockProc->createSymlinkAt("30/fd/other", "/mnt/backup/log (deleted)");

    ProcessFilter filter;
    const auto check = [&](const std::vector<pid_t>& expected) {
        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches);
        EXPECT_EQ(pids(*matches), expected);
        std::vector<pid_t> streamed;
        for (const auto& process : analyzer.streamQueryProcesses(filter)) streamed.push_back(process.pid);
        EXPECT_EQ(streamed, expected);
    };
    filter.openFileContains = "/mnt/backup";
    filter.openFileRegex.emplace(R"(\(deleted\)$)");
    check({kPidAlphaA});
    filter.openFileContains = "/mnt/Backup";
    check({});
    filter.openFileContains.reset();
    check({kPidAlphaA, kPidBravo});
    filter.openFileRegex.emplace("^pipe:");
    check({kPidAlphaA});
    filter.openFileRegex.reset();
    filter.openFileContains = "";
    check({kPidAlphaA, kPidBravo});
}

TEST_F(QueryProcessesTest, OpenFileSearchLeavesTargetsAndExcludedProcessesAlone) {
    const auto target = analyzer.getProcPath() / "target";
    mockProc->createFileAt("target", "text");
    mockProc->createFdDir(kPidAlphaA, {{3, target.string()}});
    mockProc->createFdDir(kPidBravo, {{3, target.string()}});
    ProcessFilter filter;
    filter.customPredicate = [](const ProcessInfo& process) { return process.pid == kPidAlphaA; };
    filter.openFileContains = "target";
    bool leftAlone = false;
    // A program that searches the temporary folder opens the folder of descriptors as well.
    for (int attempts = 5; !leftAlone && attempts > 0; --attempts) {
        const utils::ScopedFd events(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
        if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
        for (const auto& path : {target, analyzer.getProcPath() / "20/fd"}) {
            ASSERT_GE(::inotify_add_watch(events.get(), path.c_str(), IN_OPEN), 0);
        }

        const auto result = analyzer.queryProcesses(filter);
        ASSERT_TRUE(result);
        EXPECT_EQ(pids(*result), std::vector{kPidAlphaA});
        inotify_event event{};
        leftAlone = ::read(events.get(), &event, sizeof(event)) == -1 && errno == EAGAIN;
    }
    EXPECT_TRUE(leftAlone) << "The target or the descriptors of another process were opened";
}

TEST_F(QueryProcessesTest, OpenFileSearchSkipsDescriptorsClosedMeanwhile) {
    // The order of the names is not known, so each of the two others is closed once and wanted once.
    for (const auto& [pid, closesLower] : {std::pair{kPidAlphaA, true}, std::pair{kPidBravo, false}}) {
        SCOPED_TRACE(pid);
        mockProc->createFdDir(pid, {{3, "/tmp/3"}, {4, "/tmp/4"}, {5, "/tmp/5"}});
        const auto directory = Internal::ProcessDirectory::open(analyzer.getProcPath(), pid);
        ASSERT_TRUE(directory);
        std::vector<std::string> others{"3", "4", "5"};
        int targets = 0;
        const auto found = directory->anyOpenFile(analyzer.getProcPath(), [&](const std::string& target) {
            if (++targets > 1) return target == "/tmp/" + others.back();
            // The search has listed all three names by now.
            std::erase(others, target.substr(target.size() - 1));
            if (!closesLower) std::ranges::reverse(others);
            EXPECT_TRUE(std::filesystem::remove(analyzer.getProcPath() / std::to_string(pid) / "fd" / others.front()));
            return false;
        });
        ASSERT_TRUE(found) << found.error().message();
        EXPECT_TRUE(*found);
        EXPECT_EQ(targets, 2);
    }
}

TEST_F(QueryProcessesTest, FilterByPid) {
    ProcessFilter filter;
    filter.pidFilter = kPidAlphaB;
    filter.nameContains = "alpha";

    auto result = analyzer.queryProcesses(filter);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(*result), std::vector<pid_t>{kPidAlphaB});

    std::vector<pid_t> streamedPids;
    for (const auto& process : analyzer.streamQueryProcesses(filter)) {
        streamedPids.push_back(process.pid);
    }
    EXPECT_EQ(streamedPids, std::vector<pid_t>{kPidAlphaB});
}

TEST_F(QueryProcessesTest, PidFilterLeavesNoDescriptorOpen) {
    const auto openDescriptors = [] {
        return std::ranges::distance(std::filesystem::directory_iterator("/proc/self/fd"));
    };
    ProcessFilter filter;
    filter.pidFilter = kPidAlphaB;
    ASSERT_TRUE(analyzer.queryProcesses(filter).has_value()); // The first user lookup can leave a connection open.
    const auto before = openDescriptors();
    ASSERT_TRUE(analyzer.queryProcesses(filter).has_value());
    EXPECT_EQ(openDescriptors(), before);
}

TEST_F(QueryProcessesTest, FilterByFirstPid) {
    mockProc->buildProcess(kRootPpid).create();
    ProcessFilter filter;
    filter.pidFilter = kRootPpid;
    const auto result = analyzer.queryProcesses(filter);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(*result), std::vector<pid_t>{kRootPpid});
}

TEST_F(QueryProcessesTest, PidFilterStillAppliesOtherFilters) {
    ProcessFilter filter;
    filter.pidFilter = kPidBravo;
    filter.nameContains = "alpha";

    auto result = analyzer.queryProcesses(filter);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
    EXPECT_EQ(std::ranges::distance(analyzer.streamQueryProcesses(filter)), 0);
}

namespace {

using UnusableProcTest = MockProcTest;

void expectProcError(const fs::path& path, auto cause) {
    const ProcessAnalyzer analyzer(path);
    constexpr int pid = 1;
    ProcessFilter filter;
    filter.pidFilter = pid;
    const auto error = std::unexpected(cause);
    EXPECT_EQ(analyzer.queryProcesses(filter), error);
    EXPECT_EQ(analyzer.queryProcesses(), error);
    EXPECT_EQ(analyzer.snapshot(), error);
    EXPECT_EQ(analyzer.getParentProcess(pid), error);
    EXPECT_EQ(analyzer.getChildProcesses(pid), error);
    EXPECT_EQ(analyzer.getAllDescendantProcesses(pid), error);
}

TEST_F(UnusableProcTest, MissingDirectoryOrFileReportsCause) {
    mockProc->createFileAt("file", "x");
    expectProcError(mockRootPath / "missing", utils::UtilsError::fileNotFound);
    expectProcError(mockRootPath / "file", utils::UtilsError::notADirectory);
}

TEST_F(UnusableProcTest, SkipsLockedPidButReportsUnlistableProcDirectory) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    mockProc->buildProcess(2).create();
    mockProc->buildProcess(3).create();
    fs::permissions(mockRootPath / "2", fs::perms::none);
    EXPECT_EQ(pids(ProcessAnalyzer(mockRootPath).queryProcesses().value()), std::vector<pid_t>{3});

    // Execute-only access still lets the PID lookup find that PID 1 is absent.
    fs::permissions(mockRootPath, fs::perms::owner_exec);
    expectProcError(mockRootPath, utils::UtilsError::analyzerPermissionDenied);
}

void expectEmptyPidQuery(const ProcessAnalyzer& analyzer, pid_t pid) {
    ProcessFilter filter;
    filter.pidFilter = pid;

    auto result = analyzer.queryProcesses(filter);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());

    auto stream = analyzer.streamQueryProcesses(filter);
    EXPECT_TRUE(stream.begin() == stream.end());
}

} // namespace

TEST_F(QueryProcessesTest, PidFilterForAbsentProcessReturnsEmpty) {
    expectEmptyPidQuery(analyzer, kPidAbsent);
}

TEST(ThreadIdTest, PidFilterReturnsNoRows) {
    const std::jthread worker([] { expectEmptyPidQuery(ProcessAnalyzer{}, currentThreadId()); });
}

TEST_F(QueryProcessesTest, FilterByPpid) {
    ProcessFilter filter;
    filter.ppidFilter = kCharliePpid;
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kPidCharlie);
}

TEST_F(QueryProcessesTest, FilterByState) {
    ProcessFilter filter;
    filter.stateFilter = 'S';
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kPidCharlie);
}

// All fixture processes have the default thread count of 1, so the range-filter
// boundaries exercise both branches of applyRangeFilter.
TEST_F(QueryProcessesTest, FilterByMinThreadsInclusive) {
    ProcessFilter filter;
    filter.minThreads = 1;
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().size(), 4U);
}

TEST_F(QueryProcessesTest, FilterByMinThreadsExcludesAll) {
    ProcessFilter filter;
    filter.minThreads = 2;
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(QueryProcessesTest, FilterByMaxThreadsInclusive) {
    ProcessFilter filter;
    filter.maxThreads = 1;
    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().size(), 4U);
}

TEST_F(QueryProcessesTest, FilterByCmdlineMatchReturnsSubset) {
    ProcessFilter filter;
    filter.cmdlineContains = "alpha";

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(result.value()), (std::vector<pid_t>{kPidAlphaA, kPidAlphaB}));
}

TEST_F(QueryProcessesTest, FilterByCmdlineNoMatchReturnsEmpty) {
    ProcessFilter filter;
    filter.cmdlineContains = "zzz_no_match";

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(QueryProcessesTest, FilterByNameRegexMatchesSubset) {
    ProcessFilter filter;
    filter.nameRegex = std::regex("^alpha$");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(result.value()), (std::vector<pid_t>{kPidAlphaA, kPidAlphaB}));
}

TEST_F(QueryProcessesTest, FilterByNameRegexNoMatch) {
    ProcessFilter filter;
    filter.nameRegex = std::regex("^zzz_no_match$");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(QueryProcessesTest, CustomPredicateFiltersProcesses) {
    ProcessFilter filter;
    filter.customPredicate = [](const ProcessInfo& info) {
        return info.pid <= kPidBravo;
    };

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(result.value()), (std::vector<pid_t>{kPidAlphaA, kPidBravo}));
}

TEST_F(QueryProcessesTest, PredicateVisitsPidsInAscendingOrderBeforeSorting) {
    std::vector<pid_t> visited;
    ProcessFilter filter;
    filter.customPredicate = [&visited](const ProcessInfo& info) {
        visited.push_back(info.pid);
        return true;
    };

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::desc);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pids(*result), (std::vector<pid_t>{kPidCharlie, kPidAlphaB, kPidBravo, kPidAlphaA}));
    EXPECT_EQ(visited, (std::vector<pid_t>{kPidAlphaA, kPidBravo, kPidAlphaB, kPidCharlie}));

    visited.clear();
    for (const auto& info : analyzer.streamQueryProcesses(filter)) {
        ASSERT_FALSE(visited.empty());
        EXPECT_EQ(info.pid, visited.back());
    }
    EXPECT_EQ(visited, (std::vector<pid_t>{kPidAlphaA, kPidBravo, kPidAlphaB, kPidCharlie}));

    visited.clear();
    const auto descending = analyzer.streamQueryProcesses(filter, ProcessSortField::pid, SortOrder::desc)
                          | std::ranges::to<std::vector>();
    EXPECT_EQ(pids(descending), (std::vector<pid_t>{kPidCharlie, kPidAlphaB, kPidBravo, kPidAlphaA}));
    EXPECT_EQ(visited, (std::vector<pid_t>{kPidAlphaA, kPidBravo, kPidAlphaB, kPidCharlie}));
}

class EmptyPredicateTest : public QueryProcessesTest {};

TEST_F(EmptyPredicateTest, QueryReturnsInvalidArgument) {
    ProcessFilter filter;
    filter.customPredicate.emplace();
    const auto invalid = utils::make_error_code(utils::UtilsError::invalidArgument);

    auto result = analyzer.queryProcesses(filter);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), invalid);

    filter.pidFilter = kPidAbsent;
    result = analyzer.queryProcesses(filter);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), invalid);
}

TEST_F(EmptyPredicateTest, StreamThrowsInvalidArgumentWhenIterationBegins) {
    ProcessFilter filter;
    filter.customPredicate.emplace();

    auto stream = analyzer.streamQueryProcesses(filter);
    EXPECT_THROW(static_cast<void>(stream.begin()), std::invalid_argument);

    filter.pidFilter = kPidAbsent;
    auto pidStream = analyzer.streamQueryProcesses(filter);
    EXPECT_THROW(static_cast<void>(pidStream.begin()), std::invalid_argument);
}

// Fixture for filter integration tests requiring specific stat values.
class QueryStatFilterTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_stat_filter_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr pid_t kLowPid = 600;
    static constexpr pid_t kHighPid = 601;
    // Low process: vsize=10*1024 bytes → 10 KB virtual; priority=5
    static constexpr unsigned long kLowVsize = 10UL * 1024;
    static constexpr long kLowPriority = 5;
    // High process: vsize=100*1024 bytes → 100 KB virtual; priority=15
    static constexpr unsigned long kHighVsize = 100UL * 1024;
    static constexpr long kHighPriority = 15;

    void SetUp() override {
        MockProc::ProcStatData lowStat;
        lowStat.vsize = kLowVsize;
        lowStat.priority = kLowPriority;
        mockProc->buildProcess(kLowPid).withName("low").withParent(1).withStat(lowStat).create();

        MockProc::ProcStatData highStat;
        highStat.vsize = kHighVsize;
        highStat.priority = kHighPriority;
        mockProc->buildProcess(kHighPid).withName("high").withParent(1).withStat(highStat).create();
    }
};

TEST_F(QueryStatFilterTest, FilterByMinVmExcludesSmall) {
    // min VM of 50 KB should exclude kLowPid (10 KB) and keep kHighPid (100 KB).
    constexpr long long kMinVm = 50LL;
    ProcessFilter filter;
    filter.minVirtualMemoryKB = kMinVm;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    std::vector<pid_t> got;
    for (const auto& p : result.value()) got.push_back(p.pid);
    ASSERT_EQ(got.size(), 1U);
    EXPECT_EQ(got.front(), kHighPid);
}

TEST_F(QueryStatFilterTest, FilterByMaxVmExcludesLarge) {
    // max VM of 50 KB should keep kLowPid (10 KB) and exclude kHighPid (100 KB).
    constexpr long long kMaxVm = 50LL;
    ProcessFilter filter;
    filter.maxVirtualMemoryKB = kMaxVm;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    std::vector<pid_t> got;
    for (const auto& p : result.value()) got.push_back(p.pid);
    ASSERT_EQ(got.size(), 1U);
    EXPECT_EQ(got.front(), kLowPid);
}

TEST_F(QueryStatFilterTest, FilterByMinPriorityExcludesLow) {
    // min priority of 10 should exclude kLowPid (priority 5) and keep kHighPid (priority 15).
    constexpr int kMinPriority = 10;
    ProcessFilter filter;
    filter.minPriority = kMinPriority;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    std::vector<pid_t> got;
    for (const auto& p : result.value()) got.push_back(p.pid);
    ASSERT_EQ(got.size(), 1U);
    EXPECT_EQ(got.front(), kHighPid);
}

TEST_F(QueryStatFilterTest, FilterByMaxPriorityExcludesHigh) {
    // max priority of 10 should keep kLowPid (priority 5) and exclude kHighPid (priority 15).
    constexpr int kMaxPriority = 10;
    ProcessFilter filter;
    filter.maxPriority = kMaxPriority;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    std::vector<pid_t> got;
    for (const auto& p : result.value()) got.push_back(p.pid);
    ASSERT_EQ(got.size(), 1U);
    EXPECT_EQ(got.front(), kLowPid);
}

// Exercises the executablePathContains filter.
class QueryExecPathFilterTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_exec_filter_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr pid_t kServerPid = 700;
    static constexpr pid_t kHelperPid = 701;

    void SetUp() override {
        mockProc->buildProcess(kServerPid).withName("server").withParent(1)
            .withExe("/usr/bin/server").create();
        mockProc->buildProcess(kHelperPid).withName("helper").withParent(1)
            .withExe("/usr/lib/helper").create();
    }
};

TEST_F(QueryExecPathFilterTest, FilterByExecPathMatchReturnsSubset) {
    ProcessFilter filter;
    filter.executablePathContains = "/usr/bin";

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kServerPid);
}

TEST_F(QueryExecPathFilterTest, FilterByExecPathNoMatchReturnsEmpty) {
    ProcessFilter filter;
    filter.executablePathContains = "/opt/zzz";

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

using SocketOwnerTest = MockProcTest;

TEST_F(SocketOwnerTest, RejectsSocketsOfAReplacementProcess) {
    constexpr int pid = 42;
    constexpr int socketFd = 3;
    constexpr uint16_t port = 80;
    const ProcessAnalyzer analyzer(mockRootPath);
    const auto dir = mockRootPath / std::to_string(pid);
    mockProc->createStat(pid, {.pid = pid, .comm = "first"});
    ASSERT_EQ(::mkfifo((dir / "io").c_str(), 0600), 0);

    // Hold the last read of the first record open until the new process owns the port.
    const std::jthread replace([&] {
        const std::ofstream io(dir / "io");
        fs::rename(dir, mockRootPath / "old");
        mockProc->createStat(pid, {.pid = pid, .comm = "second", .starttime = 1});
        mockProc->createFdDir(pid, {{socketFd, "socket:[12345]"}});
        mockProc->createSocketTable(pid, "tcp",
            "header\n0: 00000000:0050 00000000:0000 0A 0 0 0 0 0 12345\n");
    });
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().localPort = port;
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches);
    EXPECT_TRUE(matches->empty());
}

TEST_F(SocketOwnerTest, UnsharedLookupsFitInMemoryWithManyUnrelatedSockets) {
    constexpr int firstPid = 100;
    constexpr int secondPid = 200;
    constexpr int socketFd = 3;
    constexpr int rows = 100'000;
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(firstPid).withFd(socketFd, "socket:[100000]").create();
    mockProc->createSymlinkAt("200/net", "../100/net");
    mockProc->buildProcess(secondPid).withFd(socketFd, "socket:[99999]").create();
    {
        std::ofstream tcp(mockRootPath / "100/net/tcp");
        tcp << "header\n";
        for (int inode = 1; inode <= rows; ++inode) {
            tcp << "0: 00000000:0050 00000000:0000 0A 0 0 0 0 0 " << inode << '\n';
        }
        ASSERT_TRUE(tcp);
    }

    const auto lookup = [&] {
        // Leave room to read the table text without keeping 100,000 decoded connections.
        rlim_t pages = 0;
        ASSERT_TRUE(std::ifstream("/proc/self/statm") >> pages);
        constexpr rlim_t allowance = 20UL * 1024 * 1024;
        const auto limit = (pages * ::sysconf(_SC_PAGESIZE)) + allowance;
        const rlimit memory{.rlim_cur = limit, .rlim_max = limit};
        ASSERT_EQ(::setrlimit(RLIMIT_AS, &memory), 0);

        ProcessFilter filter;
        filter.networkConnectionFilter.emplace();
        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches);
        EXPECT_EQ(matches->size(), 2U);

        mockProc->createSymlinkAt("100/ns/net", "net:[4026531840]");
        const auto sockets = analyzer.getNetworkConnections(firstPid);
        ASSERT_TRUE(sockets);
        ASSERT_EQ(sockets->size(), 1U);
        EXPECT_EQ(sockets->front().inode, rows);
    };
    EXPECT_EXIT({
        lookup();
        ::_exit(HasFailure() ? EXIT_FAILURE : EXIT_SUCCESS);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

// Exercises the networkConnectionFilter path in queryProcesses: only the
// process whose socket inode appears in its net/tcp with a matching port
// should survive the filter.
class QueryNetworkFilterTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_query_net_filter")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr pid_t kNetPid = 500;
    static constexpr pid_t kSilentPid = 501;
    static constexpr int kSocketFd = 10;
    static constexpr uint16_t kListeningPort = 8080;    // 0x1F90
    static constexpr uint16_t kNonListeningPort = 9999; // no process bound to this

    void SetUp() override {
        mockProc->buildProcess(kNetPid).withName("netproc").withParent(1)
            .withFd(kSocketFd, "socket:[12345]").create();
        mockProc->buildProcess(kSilentPid).withName("silent").withParent(1).create();

        // net/tcp: one LISTEN entry on port 8080 owned by inode 12345
        const std::string tcpContent =
            "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
            "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 12345 1 0000000000000000 100 0 0 10 0\n";
        mockProc->createSocketTable(kNetPid, "tcp", tcpContent);
    }
};

TEST_F(QueryNetworkFilterTest, FilterByLocalPortReturnsOnlyMatchingProcess) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.localPort = kListeningPort;
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kNetPid);
}

TEST_F(QueryNetworkFilterTest, OtherFiltersStillApply) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().localPort = kListeningPort;
    filter.nameContains = "silent";

    const auto result = analyzer.queryProcesses(filter);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
    EXPECT_EQ(std::ranges::distance(analyzer.streamQueryProcesses(filter)), 0);
}

TEST_F(QueryNetworkFilterTest, OpenFileAndSocketCanBeDifferentDescriptors) {
    for (int pid : {kNetPid, kSilentPid}) mockProc->createFdDir(pid, {{0, "/tmp/log"}});
    ProcessFilter filter;
    filter.openFileContains = "/tmp/log";
    filter.networkConnectionFilter.emplace().localPort = kListeningPort;
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches);
    EXPECT_EQ(pids(*matches), std::vector{kNetPid});
    filter.openFileContains = "/tmp/missing";
    EXPECT_EQ(std::ranges::distance(analyzer.streamQueryProcesses(filter)), 0);
}

TEST_F(QueryNetworkFilterTest, RejectsOpenFilesOfAReplacementProcess) {
    ProcessFilter filter;
    filter.openFileContains = "socket:[12345]";
    filter.customPredicate = [&](const ProcessInfo& process) {
        mockProc->createStat(process.pid, {.pid = process.pid, .comm = "replacement", .starttime = 123});
        return true;
    };
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches);
    EXPECT_TRUE(matches->empty());
}

TEST_F(QueryNetworkFilterTest, DescriptorSearchReportsResourceErrorsAndSkipsVanishedProcesses) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed";
    for (const int error : {EMFILE, ENFILE, ENOMEM, ESRCH, EACCES}) {
        SCOPED_TRACE(error);
        ProcessFilter filter;
        filter.pidFilter = kNetPid;
        filter.openFileContains = "socket:";
        filter.customPredicate = [error](const ProcessInfo&) {
            if (!refuseSystemCalls({SYS_readlinkat}, error)) ::_exit(2);
            return true;
        };
        EXPECT_EXIT({
            const auto result = analyzer.queryProcesses(filter);
            if (error == ESRCH || error == EACCES) ::_exit(result && result->empty() ? 0 : 1);
            ::_exit(!result && result.error() == std::error_code(error, std::generic_category()) ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
}

TEST_F(QueryNetworkFilterTest, DescriptorSearchReportsThatItHasNoDescriptorLeft) {
    for (const bool sockets : {false, true}) {
        for (const auto free : std::array<rlim_t, 3>{0, 1, RLIM_INFINITY}) {
            SCOPED_TRACE(std::format("sockets: {}, free descriptors: {}", sockets, free));
            ProcessFilter filter;
            filter.pidFilter = kNetPid;
            if (sockets) {
                filter.networkConnectionFilter.emplace().localPort = kListeningPort;
            } else {
                filter.openFileContains = "socket:";
            }
            // It runs between the record of the process and the search.
            if (free != RLIM_INFINITY) filter.customPredicate = [free](const ProcessInfo&) {
                const utils::ScopedFd next(::open("/dev/null", O_RDONLY | O_CLOEXEC));
                const auto count = static_cast<rlim_t>(next.get()) + free;
                const rlimit limit{.rlim_cur = count, .rlim_max = count};
                if (next.get() < 0 || ::setrlimit(RLIMIT_NOFILE, &limit) != 0) ::_exit(2);
                return true;
            };
            EXPECT_EXIT({
                const auto result = analyzer.queryProcesses(filter);
                if (free == RLIM_INFINITY) ::_exit(result && result->size() == 1 ? 0 : 1);
                ::_exit(!result && result.error() == std::errc::too_many_files_open ? 0 : 1);
            }, testing::ExitedWithCode(0), "");
        }
    }
}

TEST_F(QueryNetworkFilterTest, FilterByNonMatchingPortReturnsEmpty) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.localPort = kNonListeningPort;
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(QueryNetworkFilterTest, StreamAppliesNetworkFilterMatchingPort) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.localPort = kListeningPort;
    filter.networkConnectionFilter = netCrit;

    std::vector<pid_t> pids;
    for (const ProcessInfo& info : analyzer.streamQueryProcesses(filter)) {
        pids.push_back(info.pid);
    }
    ASSERT_EQ(pids.size(), 1U);
    EXPECT_EQ(pids.front(), kNetPid);
}

TEST_F(QueryNetworkFilterTest, StreamAppliesNetworkFilterNonMatchingPort) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.localPort = kNonListeningPort;
    filter.networkConnectionFilter = netCrit;

    std::vector<pid_t> pids;
    for (const ProcessInfo& info : analyzer.streamQueryProcesses(filter)) {
        pids.push_back(info.pid);
    }
    EXPECT_TRUE(pids.empty());
}

TEST_F(QueryNetworkFilterTest, FilterByConnectionStateMatches) {
    // The fixture's net/tcp entry has state 0x0A = LISTEN.
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.state = "LISTEN";
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kNetPid);
}

TEST_F(QueryNetworkFilterTest, FilterByConnectionStateNoMatch) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.state = "ESTABLISHED";
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(QueryNetworkFilterTest, FilterBySocketTypeAndAddressFamilyMatches) {
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.socketType = SocketType::tcp;
    netCrit.addressFamily = AddressFamily::iPv4;
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kNetPid);

    filter.networkConnectionFilter->addressFamily = AddressFamily::iPv6;
    auto ipv6Result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(ipv6Result.has_value());
    EXPECT_TRUE(ipv6Result.value().empty());
}

TEST_F(QueryNetworkFilterTest, FilterBySocketTypeUdpNoMatch) {
    // The fixture only has a net/tcp entry; no UDP connections exist.
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.socketType = SocketType::udp;
    filter.networkConnectionFilter = netCrit;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

class QuerySortTest : public MockProcTest {
protected:
    static constexpr pid_t kLowPid = 800;
    static constexpr pid_t kHighPid = 801;

    [[nodiscard]] std::vector<pid_t> sortedPids(ProcessSortField field, SortOrder order = SortOrder::asc) const {
        const auto result = ProcessAnalyzer(mockRootPath).queryProcesses({}, field, order);
        EXPECT_TRUE(result.has_value());
        return result ? pids(*result) : std::vector<pid_t>{};
    }
};

TEST_F(QuerySortTest, OrdersEveryFieldInBothDirections) {
    struct Row {
        MockProc::ProcStatData stat;
        MockProc::ProcIoStats io;
        const char* uids;
        const char* exe;
        const char* cmdline;
        const char* cwd;
        const char* swap;
    };
    constexpr unsigned long kb = 1024;
    constexpr unsigned long long big = 0x1'0000'0000; // needs more than 32 bits
    // Each field has its own order, including numeric UIDs and their text usernames.
    const auto rows = std::to_array<Row>({
        {
            .stat = {
                .pid = 1, .comm = "c", .state = 'R', .ppid = 2, .utime = 3, .stime = 4,
                .priority = 20, .num_threads = 3, .starttime = 2, .vsize = 3 * kb, .rss = 4,
            },
            .io = {.readBytes = big, .writeBytes = 2}, .uids = "20\t3\t100\t4",
            .exe = "/bin/b", .cmdline = "cmd-c", .cwd = "/work/a", .swap = "1 kB",
        },
        {
            .stat = {
                .pid = 2, .comm = "d", .state = 'T', .ppid = 4, .utime = 1, .stime = 3,
                .priority = -2, .num_threads = 2, .starttime = 1, .vsize = 2 * kb, .rss = 1,
            },
            .io = {.readBytes = 1, .writeBytes = 3}, .uids = "3\t100\t4\t20",
            .exe = "/bin/a", .cmdline = "cmd-d", .cwd = "/work/d", .swap = "4294967296 kB",
        },
        {
            .stat = {
                .pid = 3, .comm = "a", .state = 'S', .ppid = 1, .utime = 2, .stime = 1,
                .priority = 3, .num_threads = 1, .starttime = 3, .vsize = 4 * kb, .rss = 3,
            },
            .io = {.readBytes = 2, .writeBytes = big}, .uids = "100\t4\t20\t3",
            .exe = "/bin/d", .cmdline = "cmd-b", .cwd = "/work/c", .swap = "2 kB",
        },
        {
            .stat = {
                .pid = 4, .comm = "b", .state = 'D', .ppid = 3, .utime = 4, .stime = 2,
                .priority = -101, .num_threads = 4, .starttime = 4, .vsize = kb, .rss = 2,
            },
            .io = {.readBytes = 3, .writeBytes = 1}, .uids = "4\t20\t3\t100",
            .exe = "/bin/c", .cmdline = "cmd-a", .cwd = "/work/b", .swap = "3 kB",
        },
    });
    for (const auto& [stat, io, uids, exe, cmdline, cwd, swap] : rows) {
        mockProc->buildProcess(stat.pid).withName(stat.comm).withStat(stat).withIoStats(io)
            .withStatusField("Uid", uids).withStatusField("VmSwap", swap).withExe(exe).withCmdline({cmdline}).withCwd(cwd).create();
    }

    const std::map<ProcessSortField, std::vector<pid_t>> expectedOrders{
        {ProcessSortField::pid,            {1, 2, 3, 4}},
        {ProcessSortField::ppid,           {3, 1, 4, 2}},
        {ProcessSortField::rss,            {2, 4, 3, 1}},
        {ProcessSortField::vmsize,         {4, 2, 1, 3}},
        {ProcessSortField::startTime,      {2, 1, 3, 4}},
        {ProcessSortField::cpuTime,        {3, 2, 4, 1}},
        {ProcessSortField::name,           {3, 4, 1, 2}},
        {ProcessSortField::executablePath, {2, 1, 4, 3}},
        {ProcessSortField::cmdline,        {4, 3, 1, 2}},
        {ProcessSortField::uid,            {2, 4, 1, 3}},
        {ProcessSortField::user,           {3, 1, 2, 4}},
        {ProcessSortField::state,          {4, 1, 3, 2}},
        {ProcessSortField::threads,        {3, 2, 1, 4}},
        {ProcessSortField::cwd,            {1, 4, 3, 2}},
        {ProcessSortField::cpuUserTime,    {2, 3, 1, 4}},
        {ProcessSortField::cpuKernelTime,  {3, 4, 2, 1}},
        {ProcessSortField::ioReadBytes,    {2, 3, 4, 1}},
        {ProcessSortField::ioWriteBytes,   {4, 1, 2, 3}},
        {ProcessSortField::priority,       {4, 2, 3, 1}},
        {ProcessSortField::swap,           {1, 3, 4, 2}},
    };
    std::set<std::vector<pid_t>> distinctOrders;
    for (const auto& [field, order] : expectedOrders) {
        EXPECT_TRUE(distinctOrders.insert(order).second) << testing::PrintToString(field);
    }
    auto remaining = expectedOrders;
    for (const auto& [name, field] : sortFieldSpecs()) {
        SCOPED_TRACE(name);
        const auto it = remaining.find(field);
        ASSERT_NE(it, remaining.end()) << "No expected order for sort key '" << name << "'";
        auto expected = it->second;
        remaining.erase(it);
        EXPECT_EQ(sortedPids(field, SortOrder::asc), expected);
        std::ranges::reverse(expected);
        EXPECT_EQ(sortedPids(field, SortOrder::desc), expected);
    }
    EXPECT_TRUE(remaining.empty());
}

using SortUnknownLastTest = QuerySortTest;

TEST_F(SortUnknownLastTest, UnknownIoOwnersAndSwapFollowKnownValuesInBothOrders) {
    constexpr int unknownPid = kLowPid - 1;
    constexpr int rootPid = kHighPid + 1;
    mockProc->buildProcess(unknownPid).withStatusField("VmSwap", "? kB").create();
    mockProc->buildProcess(rootPid).withStatusField("Uid", "0\t1\t2\t3").withStatusField("VmSwap", "? kB").create();
    mockProc->buildProcess(kHighPid).withStatusField("Uid", "1\t0\t3\t2").withStatusField("VmSwap", "1 kB")
        .withIoStats({.readBytes = 1, .writeBytes = 1}).create();
    mockProc->buildProcess(kLowPid).withStatusField("VmSwap", "0 kB").create();
    mockProc->createIo(kLowPid, {});

    for (const auto& [field, zeroPid, otherUnknown] : {
             std::tuple{ProcessSortField::ioReadBytes, kLowPid, rootPid},
             std::tuple{ProcessSortField::ioWriteBytes, kLowPid, rootPid},
             std::tuple{ProcessSortField::uid, rootPid, kLowPid},
             std::tuple{ProcessSortField::user, rootPid, kLowPid},
             std::tuple{ProcessSortField::swap, kLowPid, rootPid},
         }) {
        SCOPED_TRACE(testing::PrintToString(field));
        EXPECT_EQ(sortedPids(field, SortOrder::asc), (std::vector<pid_t>{zeroPid, kHighPid, unknownPid, otherUnknown}));
        EXPECT_EQ(sortedPids(field, SortOrder::desc), (std::vector<pid_t>{kHighPid, zeroPid, unknownPid, otherUnknown}));
    }
}

TEST_F(SortUnknownLastTest, CpuTimeCanExceedSignedTickRange) {
    MockProc::ProcStatData stat;
    stat.utime = std::numeric_limits<long long>::max();
    mockProc->buildProcess(kHighPid).withStat(stat).create();
    stat.stime = 1;
    mockProc->buildProcess(kLowPid).withStat(stat).create();

    EXPECT_EQ(sortedPids(ProcessSortField::cpuTime), (std::vector<pid_t>{kHighPid, kLowPid}));
}

// ── Item 7: cmdlineRegex and executablePathRegex filter tests ──────────────

TEST(QueryCmdlineRegexFilter, FilterByCmdlineRegexMatchesSubset) {
    constexpr pid_t kPidA = 830;
    constexpr pid_t kPidB = 831;
    MockProc mockProc("mock_proc_cmdline_regex_match");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("alpha").withParent(1)
        .withCmdline({"/usr/bin/alpha", "--verbose"}).create();
    mockProc.buildProcess(kPidB).withName("beta").withParent(1)
        .withCmdline({"/usr/bin/beta", "--quiet"}).create();

    ProcessFilter filter;
    filter.cmdlineRegex = std::regex("^/usr/bin/alpha");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kPidA);
}

TEST(QueryCmdlineRegexFilter, FilterByCmdlineRegexNoMatch) {
    constexpr pid_t kPidA = 832;
    constexpr pid_t kPidB = 833;
    MockProc mockProc("mock_proc_cmdline_regex_nomatch");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("alpha").withParent(1)
        .withCmdline({"/usr/bin/alpha"}).create();
    mockProc.buildProcess(kPidB).withName("beta").withParent(1)
        .withCmdline({"/usr/bin/beta"}).create();

    ProcessFilter filter;
    filter.cmdlineRegex = std::regex("^/opt/local/");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST(QueryExecPathRegexFilter, FilterByExecPathRegexMatchesSubset) {
    constexpr pid_t kPidA = 834;
    constexpr pid_t kPidB = 835;
    MockProc mockProc("mock_proc_exepath_regex_match");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("svc").withParent(1)
        .withExe("/usr/lib/systemd/systemd").create();
    mockProc.buildProcess(kPidB).withName("usr").withParent(1)
        .withExe("/usr/bin/grep").create();

    ProcessFilter filter;
    filter.executablePathRegex = std::regex("systemd$");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kPidA);
}

TEST(QueryExecPathRegexFilter, FilterByExecPathRegexNoMatch) {
    constexpr pid_t kPidA = 836;
    constexpr pid_t kPidB = 837;
    MockProc mockProc("mock_proc_exepath_regex_nomatch");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("svc").withParent(1)
        .withExe("/usr/lib/systemd/systemd").create();
    mockProc.buildProcess(kPidB).withName("usr").withParent(1)
        .withExe("/usr/bin/grep").create();

    ProcessFilter filter;
    filter.executablePathRegex = std::regex("^/opt/");

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

class QueryNetworkRemoteFilterTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_query_net_remote")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr pid_t kListenPid = 840;
    static constexpr pid_t kEstabPid  = 841;
    static constexpr pid_t kDnsPid    = 842;
    static constexpr uint16_t kRemotePort = 443;
    static constexpr uint16_t kUnusedPort = 80;
    static constexpr int kSocketFdRemote = 10;

    void SetUp() override {
        mockProc->buildProcess(kListenPid).withName("listener").withParent(1)
            .withFd(kSocketFdRemote, "socket:[22001]").create();
        mockProc->buildProcess(kEstabPid).withName("connected").withParent(1)
            .withFd(kSocketFdRemote, "socket:[22002]").create();
        mockProc->buildProcess(kDnsPid).withName("dns").withParent(1)
            .withFd(kSocketFdRemote, "socket:[22003]").create();

        // net/tcp: LISTEN (inode 22001) + ESTABLISHED to 10.2.3.4:443 (inode 22002).
        const std::string peer = std::endian::native == std::endian::little ? "0403020A:01BB" : "0A020304:01BB";
        const std::string tcpContent =
            "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
            "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 22001 1 0000000000000000 100 0 0 10 0\n"
            "   1: 00000000:1F90 " + peer + " 01 00000000:00000000 00:00000000 00000000  1000        0 22002 1 0000000000000000 100 0 0 10 0\n";
        for (const auto pid : {kListenPid, kEstabPid, kDnsPid}) {
            mockProc->createSocketTable(pid, "tcp", tcpContent);
            mockProc->createSocketTable(pid, "udp",
                "header\n0: 00000000:1F90 08080808:0035 01 0 0 0 1000 0 22003\n");
        }
    }

    void expectPids(const ProcessFilter& filter, const std::vector<pid_t>& expected) {
        for (const bool withLinks : {false, true}) {
            SCOPED_TRACE(withLinks);
            if (withLinks) {
                for (const auto pid : {kListenPid, kEstabPid, kDnsPid}) {
                    mockProc->createSymlinkAt(std::to_string(pid) + "/ns/net", "net:[4026531840]");
                }
            }
            const auto matches = analyzer.queryProcesses(filter);
            ASSERT_TRUE(matches.has_value());
            EXPECT_EQ(pids(*matches), expected);
            const auto streamed = analyzer.streamQueryProcesses(filter) | std::ranges::to<std::vector>();
            EXPECT_EQ(pids(streamed), expected);
        }
    }
};

TEST_F(QueryNetworkRemoteFilterTest, FilterByRemotePortMatches) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().remotePort = kRemotePort;
    expectPids(filter, {kEstabPid});
}

TEST_F(QueryNetworkRemoteFilterTest, FilterByRemotePortNoMatch) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().remotePort = kUnusedPort;
    expectPids(filter, {});
}

TEST_F(QueryNetworkRemoteFilterTest, FilterByEstablishedUdp) {
    ProcessFilter filter;
    auto& criteria = filter.networkConnectionFilter.emplace();
    criteria.socketType = SocketType::udp;
    criteria.addressFamily = AddressFamily::iPv4;
    criteria.state = "ESTABLISHED";
    expectPids(filter, {kDnsPid});
}

TEST_F(QueryNetworkRemoteFilterTest, FilterByRemoteAddressRegexMatches) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().remoteAddressRegex = std::regex("^10\\.2");
    expectPids(filter, {kEstabPid});
}

TEST_F(QueryNetworkRemoteFilterTest, FilterByRemoteAddressRegexNoMatch) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().remoteAddressRegex = std::regex("^192\\.");
    expectPids(filter, {});
}

TEST_F(QueryNetworkRemoteFilterTest, FilterByRemoteAddressContainsMatches) {
    ProcessFilter filter;
    filter.networkConnectionFilter.emplace().remoteAddressContains = "10.2";
    expectPids(filter, {kEstabPid});
}

// The test executable's account lookup leaves both UIDs unresolved so these
// processes use numeric usernames.
class QueryUidUserFilterTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_uid_user_filter_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr pid_t kLowUidPid    = 900;
    static constexpr pid_t kHighUidPid   = 901;
    static constexpr uint32_t kLowUid    = 100;
    static constexpr uint32_t kHighUid   = 200;
    static constexpr uint32_t kAbsentUid = 999;

    void SetUp() override {
        mockProc->buildProcess(kLowUidPid).withName("low-uid").withParent(1)
            .withStatusField("Uid", "100\t200\t300\t400").create();
        mockProc->buildProcess(kHighUidPid).withName("high-uid").withParent(1)
            .withStatusField("Uid", "200\t100\t300\t400").create();
    }
};

TEST_F(QueryUidUserFilterTest, UidFilterMatchesRealUid) {
    ProcessFilter filter;
    filter.uidFilter = kLowUid;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kLowUidPid);
    EXPECT_EQ(result.value().front().uid, kLowUid);
}

TEST_F(QueryUidUserFilterTest, FilterByUidFilterNoMatch) {
    ProcessFilter filter;
    filter.uidFilter = kAbsentUid;

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

// Item 4 — userFilter integration (uses username string match)
TEST_F(QueryUidUserFilterTest, FilterByUserFilterMatches) {
    ProcessFilter filter;
    filter.userFilter = "100";

    auto result = analyzer.queryProcesses(filter, ProcessSortField::pid, SortOrder::asc);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().pid, kLowUidPid);
}

TEST_F(QuerySortTest, SortsStartTimesWithinOneSecond) {
    mockProc->buildProcess(kLowPid).withStat({.comm = "later", .starttime = 1}).create();
    mockProc->buildProcess(kHighPid).create(); // starts at tick 0
    EXPECT_EQ(sortedPids(ProcessSortField::startTime), (std::vector<pid_t>{kHighPid, kLowPid}));
}

TEST_F(QuerySortTest, EqualValuesStayInPidOrder) {
    // An unstable sort keeps the order of a short list by chance.
    constexpr int processCount = 40;
    for (int i = 0; i < processCount; ++i) {
        mockProc->buildProcess(kLowPid + i).create();
    }
    for (const auto& [name, field] : sortFieldSpecs()) {
        if (field == ProcessSortField::pid) continue;
        SCOPED_TRACE(name);
        for (const auto order : {SortOrder::asc, SortOrder::desc}) {
            const auto pids = sortedPids(field, order);
            EXPECT_EQ(pids.size(), processCount);
            EXPECT_TRUE(std::ranges::is_sorted(pids));
        }
    }
}
