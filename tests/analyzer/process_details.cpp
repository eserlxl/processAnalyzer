// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/process_model.h"
#include "cli/command_test.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h" // For MockProc
#include "utils/types.h"             // For UtilsError / make_error_code

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <latch>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <pwd.h>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {

constexpr uid_t mockUid = 424242;
constexpr uid_t aliceUid = 1000;
constexpr size_t longUserNameSize = 2048;
thread_local std::string mockUserName;
thread_local std::vector<int> mockLookupErrors; // one for each of the next lookups
thread_local bool mockServiceDown = false;
thread_local int mockLookups = 0;

} // namespace

// Resolve accounts within the test executable so records never consult host NSS.
extern "C" int getpwuid_r(uid_t uid, struct passwd* resultbuf, char* buffer, size_t buflen, struct passwd** result) {
    *result = nullptr;
    ++mockLookups;
    if (mockServiceDown) return EAGAIN;
    if (!mockLookupErrors.empty()) {
        const int error = mockLookupErrors.front();
        mockLookupErrors.erase(mockLookupErrors.begin());
        return error;
    }
    std::string_view name;
    if (uid == mockUid) name = mockUserName;
    if (uid == aliceUid) name = "alice";
    if (name.empty()) return 0;
    if (buflen <= name.size()) return ERANGE;
    std::ranges::copy(name, buffer);
    buffer[name.size()] = '\0';
    *resultbuf = {};
    resultbuf->pw_uid = uid;
    resultbuf->pw_name = buffer;
    *result = resultbuf;
    return 0;
}

// Direct coverage for getProcessDetails parsing and the hierarchy/snapshot API.
class ProcessDetailsTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_details_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kInitPpid = 1;
    static constexpr int kStandalonePid = 4242;
    static constexpr int kParent = 4300;
    static constexpr int kChild1 = 4301;
    static constexpr int kChild2 = 4302;
    static constexpr int kGrand = 4303;
    static constexpr int kAbsentPid = 9999;
    static constexpr uid_t kUid = 1000;
    static constexpr long long kRssKb = 2048;
    static constexpr long long kSwapKb = 1536;
    static constexpr long kThreads = 4;

    void SetUp() override {
        mockProc->buildProcess(kStandalonePid)
            .withName("myproc")
            .withParent(kInitPpid)
            .withCmdline({"myproc", "--flag"})
            .withExe("/usr/bin/myproc")
            .withCwd(std::filesystem::temp_directory_path())
            .withStatusField("Uid", "1000\t1001\t1002\t1003")
            .withStatusField("VmRSS", "2048 kB")
            .withStatusField("VmSwap", "1536 kB")
            .withStatusField("Threads", "4")
            .create();

        // Hierarchy: parent -> {child1, child2}; child1 -> grand.
        mockProc->buildProcess(kParent).withName("parent").create();
        mockProc->buildProcess(kChild1).withName("child1").withParent(kParent).create();
        mockProc->buildProcess(kChild2).withName("child2").withParent(kParent).create();
        mockProc->buildProcess(kGrand).withName("grand").withParent(kChild1).create();
    }

    static std::vector<pid_t> sortedPids(const std::vector<ProcessInfo>& procs) {
        std::vector<pid_t> out;
        out.reserve(procs.size());
        for (const auto& p : procs) {
            out.push_back(p.pid);
        }
        std::ranges::sort(out);
        return out;
    }
};

TEST_F(ProcessDetailsTest, GetProcessDetailsParsesFields) {
    auto result = analyzer.getProcessDetails(kStandalonePid);
    ASSERT_TRUE(result.has_value());
    const ProcessInfo& info = result.value();

    EXPECT_EQ(info.pid, kStandalonePid);
    EXPECT_EQ(info.name, "myproc");
    EXPECT_EQ(info.ppid, kInitPpid);
    EXPECT_EQ(info.state, "R"); // default stat state
    EXPECT_TRUE(info.uidKnown);
    EXPECT_EQ(info.uid, kUid);
    EXPECT_EQ(info.residentMemoryKB, kRssKb);
    EXPECT_TRUE(info.swapKnown);
    EXPECT_EQ(info.swapKB, kSwapKb);
    EXPECT_EQ(info.threadCount, kThreads);
    EXPECT_EQ(info.cmdline, "myproc --flag");
    EXPECT_EQ(info.executablePath, "/usr/bin/myproc");
    EXPECT_EQ(info.currentWorkingDirectory, std::filesystem::temp_directory_path().string());
}

// The guide promises this. A shared buffer mixes up the records; only a build with -fsanitize=thread sees other shared data.
TEST_F(ProcessDetailsTest, SeveralThreadsCanShareOneAnalyzer) {
    std::latch start{2};
    const auto readAgain = [&](int pid) {
        constexpr int rounds = 200;
        const auto text = std::to_string(pid);
        ProcessFilter filter;
        filter.networkConnectionFilter.emplace().localPort = static_cast<uint16_t>(pid);
        mockUserName = text; // each thread has its own
        start.arrive_and_wait();
        for (int i = 0; i < rounds; ++i) {
            const auto records = analyzer.queryProcesses(filter);
            ASSERT_TRUE(records.has_value());
            ASSERT_EQ(records->size(), 1U);
            const auto& record = records->front();
            ASSERT_EQ(record.pid, pid);
            ASSERT_EQ(record.name, text);
            ASSERT_EQ(record.username, text);
            ASSERT_EQ(record.cmdline, text);
            ASSERT_EQ(record.executablePath, "/" + text);
        }
    };
    constexpr auto pids = std::to_array({10, 20});
    for (const int pid : pids) {
        const auto text = std::to_string(pid);
        mockProc->buildProcess(pid).withName(text).withCmdline({text}).withExe("/" + text)
            .withStatusField("Uid", std::to_string(mockUid) + "\t1\t2\t3")
            .withFd(3, "socket:[" + text + "]").create();
        mockProc->createSocketTable(pid, "tcp", std::format(
            "header\n0: 0100007F:{:04X} 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 {}\n", pid, pid));
        mockProc->createSocketTable(pid, "udp", "");
        mockProc->createSymlinkAt(text + "/ns/net", "net:[" + text + "]");
    }
    const std::jthread other(readAgain, pids.back());
    readAgain(pids.front());
    mockUserName.clear();
}

TEST_F(ProcessDetailsTest, GetProcessDetailsAbsentPidReturnsError) {
    auto result = analyzer.getProcessDetails(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST(ThreadIdTest, ProcessDetailsReturnProcessNotFound) {
    const std::jthread worker([] {
        const auto result = ProcessAnalyzer{}.getProcessDetails(currentThreadId());
        ASSERT_FALSE(result.has_value());
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    });
}

TEST_F(ProcessDetailsTest, GetChildProcessesReturnsDirectChildren) {
    auto result = analyzer.getChildProcesses(kParent);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(sortedPids(result.value()), (std::vector<pid_t>{kChild1, kChild2}));
}

TEST_F(ProcessDetailsTest, GetParentProcessReturnsParent) {
    auto result = analyzer.getParentProcess(kChild1);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().pid, kParent);
}

TEST_F(ProcessDetailsTest, GetParentProcessOfInitChildReturnsError) {
    // kStandalonePid has ppid 1, and PID 1 is absent from this fixture's mock /proc.
    auto result = analyzer.getParentProcess(kStandalonePid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(ProcessDetailsTest, SnapshotReturnsAllProcesses) {
    auto result = analyzer.snapshot();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(sortedPids(result.value()),
              (std::vector<pid_t>{kStandalonePid, kParent, kChild1, kChild2, kGrand}));
}

TEST_F(ProcessDetailsTest, GetAllDescendantProcessesIncludesGrandchild) {
    auto result = analyzer.getAllDescendantProcesses(kParent);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(sortedPids(result.value()), (std::vector<pid_t>{kChild1, kChild2, kGrand}));
}

TEST_F(ProcessDetailsTest, GetChildProcessesReturnsEmptyForLeafProcess) {
    auto result = analyzer.getChildProcesses(kGrand);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(ProcessDetailsTest, GetAllDescendantProcessesReturnsEmptyForLeafProcess) {
    auto result = analyzer.getAllDescendantProcesses(kGrand);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(ProcessDetailsTest, GetParentProcessAbsentPidReturnsError) {
    auto result = analyzer.getParentProcess(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(ProcessDetailsTest, GetChildProcessesAbsentPidReturnsEmpty) {
    auto result = analyzer.getChildProcesses(kInitPpid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST_F(ProcessDetailsTest, GetAllDescendantProcessesAbsentPidReturnsEmpty) {
    auto result = analyzer.getAllDescendantProcesses(kInitPpid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST(GetParentProcessTest, KernelThreadPpidZeroReturnsError) {
    constexpr int kKernelPid = 8800;
    MockProc mockProc("mock_proc_kernel_thread_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kKernelPid).withName("kthread").withParent(0).create();
    auto result = analyzer.getParentProcess(kKernelPid);
    EXPECT_FALSE(result.has_value());
}

TEST(SnapshotTest, EmptyProcReturnsEmptyVector) {
    MockProc mockProc("mock_proc_snapshot_empty_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    auto result = analyzer.snapshot();
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST(SnapshotTest, OneFreeDescriptorAllowsListingButStopsProcessScans) {
    MockProc mockProc("mock_proc_one_descriptor");
    constexpr int pid = 1;
    mockProc.buildProcess(pid).create();
    const ProcessAnalyzer analyzer(mockProc.getPath());

    const auto scan = [&] {
        // dup finds the lowest free descriptor, even if the test runner has extra files open.
        utils::ScopedFd next(::dup(STDERR_FILENO));
        ASSERT_GE(next.get(), 0);
        const auto limit = static_cast<rlim_t>(next.get()) + 1;
        const rlimit oneFree{.rlim_cur = limit, .rlim_max = limit};
        ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &oneFree), 0);
        ASSERT_EQ(next.close(), 0);

        ASSERT_EQ(analyzer.getPids(), std::vector{pid});
        const auto exhausted = std::unexpected(std::errc::too_many_files_open);
        EXPECT_EQ(analyzer.queryProcesses(), exhausted);
        EXPECT_EQ(analyzer.snapshot(), exhausted);
        EXPECT_EQ(analyzer.getAllDescendantProcesses(pid), exhausted);
        constexpr auto noWait = std::chrono::milliseconds(0);
        EXPECT_EQ(analyzer.getProcessUsage({pid}, noWait), exhausted);
    };
    EXPECT_EXIT({
        scan();
        exitWithAssertions();
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(ProcessDetailsTest, ReadsWithStandardInputClosed) {
    EXPECT_EXIT({
        ::close(STDIN_FILENO); // The folder of the process gets the descriptor 0.
        ::_exit(ProcessAnalyzer("/proc").getProcessDetails(::getpid()) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

// parseStatFile() must reject a /proc/[pid]/stat that lacks the comm parentheses
// or is truncated before the fixed numeric field sequence, rather than returning
// a half-populated ProcessInfo. Overwrite the builder's well-formed stat to drive
// each error branch directly.
TEST_F(ProcessDetailsTest, GetProcessDetailsMalformedStatReturnsError) {
    const auto parsingError =
        utils::make_error_code(utils::UtilsError::analyzerParsingError);

    // (a) Valid leading PID but no comm parentheses -> paren-absence branch.
    constexpr int kNoParenPid = 4400;
    mockProc->buildProcess(kNoParenPid).withName("noparen").create();
    mockProc->createFileAt(std::filesystem::path(std::to_string(kNoParenPid)) / "stat",
                           std::to_string(kNoParenPid) + " comm-without-parens R 1\n");
    auto noParen = analyzer.getProcessDetails(kNoParenPid);
    ASSERT_FALSE(noParen.has_value());
    EXPECT_EQ(noParen.error(), parsingError);

    // (b) Valid PID and comm but truncated before the numeric fields -> field
    // read-failure branch.
    constexpr int kTruncatedPid = 4401;
    mockProc->buildProcess(kTruncatedPid).withName("trunc").create();
    mockProc->createFileAt(std::filesystem::path(std::to_string(kTruncatedPid)) / "stat",
                           std::to_string(kTruncatedPid) + " (trunc) S\n");
    auto truncated = analyzer.getProcessDetails(kTruncatedPid);
    ASSERT_FALSE(truncated.has_value());
    EXPECT_EQ(truncated.error(), parsingError);
}

// A name can contain parentheses, such as "(sd-pam)". It begins after the first
// one on the line and ends before the last.
TEST_F(ProcessDetailsTest, GetProcessDetailsParsesCommWithParentheses) {
    constexpr int kParenPid = 4402;
    for (const auto* name : {"(weird)proc", "weird)proc"}) {
        SCOPED_TRACE(name);
        mockProc->buildProcess(kParenPid).withName(name).withParent(kInitPpid).create();
        auto result = analyzer.getProcessDetails(kParenPid);
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(result->name, name);
    }
}

TEST_F(ProcessDetailsTest, GetProcessDetailsParsesNonzeroStatFlags) {
    constexpr int flaggedPid = 4403;
    constexpr unsigned int statFlags = 42U;
    constexpr unsigned long statUtime = 300UL;
    constexpr unsigned long statStime = 120UL;

    MockProc::ProcStatData stat;
    stat.flags = statFlags;
    stat.utime = statUtime;
    stat.stime = statStime;

    mockProc->buildProcess(flaggedPid)
        .withName("flagged")
        .withParent(kInitPpid)
        .withStat(stat)
        .create();

    auto result = analyzer.getProcessDetails(flaggedPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().ppid, kInitPpid);
    EXPECT_EQ(result.value().cpuUserTimeTicks, static_cast<long long>(statUtime));
    EXPECT_EQ(result.value().cpuKernelTimeTicks, static_cast<long long>(statStime));
}

TEST_F(ProcessDetailsTest, GetProcessDetailsAllowsEmptyCmdlineFromBuilder) {
    constexpr int kworkerPid = 4404;
    mockProc->buildProcess(kworkerPid)
        .withName("kworker")
        .withParent(0)
        .withCmdline({})
        .create();

    auto result = analyzer.getProcessDetails(kworkerPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().name, "kworker");
    EXPECT_TRUE(result.value().cmdline.empty());
}

TEST_F(ProcessDetailsTest, GetProcessDetailsPreservesTrailingSpaceInCmdlineArgument) {
    constexpr int spaceArgPid = 4405;
    mockProc->buildProcess(spaceArgPid)
        .withName("spacearg")
        .withParent(kInitPpid)
        .withCmdline({"arg "})
        .create();

    auto result = analyzer.getProcessDetails(spaceArgPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().cmdline, "arg ");
}

TEST_F(ProcessDetailsTest, CutsAVeryLongCommandLine) {
    constexpr int longCmdlinePid = 4407;
    constexpr std::size_t limit = std::size_t{128} * 1024;
    mockProc->buildProcess(longCmdlinePid).withCmdline({std::string(limit - 2, 'a'), "bcd"}).create();

    const auto result = analyzer.getProcessDetails(longCmdlinePid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result->cmdline, std::string(limit - 2, 'a') + " b");
}

TEST_F(ProcessDetailsTest, GetProcessDetailsDoesNotParseEscapedStatusNameAsFields) {
    constexpr int escapedNamePid = 4406;
    mockProc->buildProcess(escapedNamePid)
        .withName("evil\\name\nVmRSS: 99999 kB")
        .withParent(kInitPpid)
        .create();

    auto result = analyzer.getProcessDetails(escapedNamePid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().residentMemoryKB, 0LL);
}

class ProcessRecordTest : public MockProcTest {
protected:
    static constexpr int pid = 4242;
    static constexpr int otherPid = 4243;

    void TearDown() override {
        mockUserName.clear();
        mockLookupErrors.clear();
        MockProcTest::TearDown();
    }

    void createProcessWithMockUid(int processId, uid_t uid = mockUid) {
        mockProc->buildProcess(processId).withName("mock-user")
            .withStatusField("Uid", std::to_string(uid) + "\t1\t2\t3")
            .create();
    }
};

using RecordNumbersTest = MockProcTest;

TEST_F(RecordNumbersTest, IgnoresDigitGroupingInTheGlobalLocale) {
    constexpr int pid = 4242;
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->buildProcess(pid).withName("main")
        .withStatusField("Uid", "4294967295\t0\t1\t2")
        .withStatusField("VmRSS", "2048 kB")
        .withStatusField("Threads", "3")
        .withIoStats({.readBytes = 1, .writeBytes = 2}).create();
    MockProc::AddThreadOptions thread;
    thread.name = "main";
    thread.statData.utime = 3;
    thread.statData.stime = 4;
    mockProc->addThread(pid, pid, thread);
    mockProc->createFileAt("diskstats", "8 0 sda 1000 2 3 4 5 6 7 8 9 10 11\n");
    mockProc->createNetDev({{.interface = "eth0", .rx_bytes = 1, .tx_bytes = 2}});

    struct GroupedDigits : std::numpunct<char> {
        [[nodiscard]] char do_thousands_sep() const override { return ' '; }
        [[nodiscard]] std::string do_grouping() const override { return "\3"; }
    };
    struct RestoreLocale {
        std::locale previous = std::locale::global(std::locale(std::locale::classic(), new GroupedDigits));
        ~RestoreLocale() { std::locale::global(previous); }
    };
    const RestoreLocale restore;

    const auto record = analyzer.getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_TRUE(record->uidKnown);
    EXPECT_EQ(record->uid, std::numeric_limits<uid_t>::max());
    EXPECT_EQ(record->residentMemoryKB, 2048);
    EXPECT_EQ(record->threadCount, 3);
    EXPECT_TRUE(record->ioAvailable);
    EXPECT_EQ(record->ioReadBytes, 1);
    EXPECT_EQ(record->ioWriteBytes, 2);

    const auto threads = analyzer.getProcessThreads(pid);
    ASSERT_TRUE(threads.has_value());
    ASSERT_EQ(threads->size(), 1U);
    EXPECT_EQ(threads->front().cpuUserTimeTicks, 3);
    EXPECT_EQ(threads->front().cpuKernelTimeTicks, 4);

    const auto disks = analyzer.getSystemDiskIoStats();
    ASSERT_TRUE(disks.has_value());
    ASSERT_EQ(disks->size(), 1U);
    EXPECT_EQ(disks->front().readsCompleted, 1000U);

    const auto interfaces = analyzer.getNetworkInterfaceStats();
    ASSERT_TRUE(interfaces.has_value());
    ASSERT_EQ(interfaces->size(), 1U);
    EXPECT_EQ(interfaces->front().rxBytes, 1U);
    EXPECT_EQ(interfaces->front().txBytes, 2U);
}

TEST_F(RecordNumbersTest, ConvertsUnsignedVirtualBytesBeforeStoringKilobytes) {
    constexpr int pid = 4242;
    mockProc->createProcFile(pid, "stat",
        "4242 (worker) S 1 0 0 -1 -1 0 0 0 0 0 1 2 0 0 -3 -2 1 0 0 18446744073709551615 0\n");

    const auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->virtualMemoryKB, std::numeric_limits<uint64_t>::max() / 1024);
    EXPECT_EQ(record->priority, -3);
    EXPECT_EQ(record->nice, -2);
}

TEST_F(RecordNumbersTest, RejectsBrokenStatNumbers) {
    constexpr int pid = 4242;
    const ProcessAnalyzer analyzer(mockRootPath);
    const std::string prefix = "4242 (worker) S 1 0 0 -1 -1 0 0 0 0 0 1 2 0 0 20 0 ";
    for (const auto* tail : {
             "-1 0 0 0 0", "1 0 -1 0 0", "1 0 0 -1 0", "1 0 0 0 -1",
             "1 0 0 0 100abc", "1 0 0 0 9223372036854775807",
         }) {
        SCOPED_TRACE(tail);
        mockProc->createProcFile(pid, "stat", prefix + tail + '\n');
        EXPECT_EQ(analyzer.getProcessDetails(pid),
                  std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError)));
    }
    mockProc->createProcFile(pid, "stat", "1" + prefix + "1 0 0 0 0\n"); // the record of another process
    EXPECT_EQ(analyzer.getProcessDetails(pid),
              std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError)));
}

TEST_F(RecordNumbersTest, InvalidStatusAndIoKeepStatValuesAndUnknownFlags) {
    constexpr int pid = 4242;
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr unsigned long virtualBytes = 2048;
    mockProc->buildProcess(pid).withStat({.comm = "worker", .num_threads = 3, .vsize = virtualBytes}).create();
    for (const std::string value : {"-1", "100abc", "18446744073709551616"}) {
        SCOPED_TRACE(value);
        mockProc->createStatus(pid, {
            {"Uid", "1\t2\t3\t" + value}, {"VmSize", value + " kB"}, {"VmRSS", value + " kB"},
            {"VmSwap", value + " kB"}, {"Threads", value},
        });
        mockProc->createProcFile(pid, "io", "read_bytes: 1\nwrite_bytes: " + value + '\n');
        const auto record = analyzer.getProcessDetails(pid);
        ASSERT_TRUE(record.has_value());
        EXPECT_FALSE(record->uidKnown);
        EXPECT_EQ(record->virtualMemoryKB, 2);
        EXPECT_EQ(record->residentMemoryKB, 0);
        EXPECT_FALSE(record->swapKnown);
        EXPECT_EQ(record->swapKB, 0);
        EXPECT_EQ(record->threadCount, 3);
        EXPECT_FALSE(record->ioAvailable);
    }
}

TEST_F(RecordNumbersTest, SwapIsZeroWithoutItsLineAndUnknownWithoutStatus) {
    constexpr int pid = 4242;
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createStat(pid, {.pid = pid, .comm = "worker"});
    const auto withoutStatus = analyzer.getProcessDetails(pid);
    ASSERT_TRUE(withoutStatus.has_value());
    EXPECT_FALSE(withoutStatus->swapKnown);
    EXPECT_EQ(withoutStatus->swapKB, 0);

    mockProc->createProcFile(pid, "status", ""); // what a copy keeps of a process that ended meanwhile
    const auto emptyStatus = analyzer.getProcessDetails(pid);
    ASSERT_TRUE(emptyStatus.has_value());
    EXPECT_FALSE(emptyStatus->swapKnown);

    mockProc->createStatus(pid, {{"Uid", "1\t2\t3\t4"}});
    const auto kernelThread = analyzer.getProcessDetails(pid);
    ASSERT_TRUE(kernelThread.has_value());
    EXPECT_TRUE(kernelThread->swapKnown);
    EXPECT_EQ(kernelThread->swapKB, 0);

    for (const auto* damaged : {"", "256", "256 k", "256 kB kB"}) {
        mockProc->createStatus(pid, {{"Uid", "1\t2\t3\t4"}, {"VmSwap", damaged}});
        const auto record = analyzer.getProcessDetails(pid);
        ASSERT_TRUE(record.has_value());
        EXPECT_FALSE(record->swapKnown) << damaged;
        EXPECT_EQ(record->swapKB, 0) << damaged;
    }
}

TEST_F(RecordNumbersTest, ReadsIoAfterAnUnrelatedWideCounter) {
    constexpr int pid = 4242;
    mockProc->buildProcess(pid).create();
    mockProc->createProcFile(pid, "io", "rchar: 18446744073709551615\nread_bytes: 1\nwrite_bytes: 2\n");
    const auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_TRUE(record->ioAvailable);
    EXPECT_EQ(record->ioReadBytes, 1);
    EXPECT_EQ(record->ioWriteBytes, 2);
}

using CommandLineTest = ProcessRecordTest;

TEST_F(CommandLineTest, RemovesOnlyTrailingNulPaddingBeforeMatching) {
    constexpr size_t padding = 40;
    mockProc->buildProcess(pid).withCmdline({"server ", "", "ready" + std::string(padding - 1, '\0')}).create();
    ProcessFilter filter;
    filter.cmdlineRegex.emplace("ready$");
    const auto matches = ProcessAnalyzer(mockRootPath).queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    ASSERT_EQ(matches->size(), 1U);
    EXPECT_EQ(matches->front().cmdline, "server   ready");
}

class NiceAndUnknownTest : public MockProcTest {
protected:
    static constexpr int pid = 4242;
};

TEST_F(NiceAndUnknownTest, ReadsNiceSeparatelyFromPriority) {
    constexpr int nice = -5;
    constexpr int priority = 15;
    MockProc::ProcStatData stat;
    stat.nice = nice;
    stat.priority = priority;
    mockProc->buildProcess(pid).withStat(stat).create();

    const auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->nice, nice);
    EXPECT_EQ(record->priority, priority);
}

TEST_F(NiceAndUnknownTest, CounterThatDoesNotFitFailsTheRecord) {
    MockProc::ProcStatData stat;
    stat.utime = std::numeric_limits<decltype(stat.utime)>::max();
    mockProc->buildProcess(pid).withStat(stat).create();

    const auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_FALSE(record.has_value());
    EXPECT_EQ(record.error(), utils::make_error_code(utils::UtilsError::analyzerParsingError));
}

TEST_F(NiceAndUnknownTest, UnknownOwnerMatchesNoUserFilter) {
    ProcessFilter byUid;
    byUid.uidFilter = 0;
    ProcessFilter byName;
    byName.userFilter = "Unknown";
    mockProc->buildProcess(pid).create();
    const ProcessAnalyzer analyzer(mockRootPath);

    for (const auto* status : {"Name:\tworker\n", "Uid:\t0\t1\t2\n"}) {
        SCOPED_TRACE(status);
        mockProc->createProcFile(pid, "status", status);
        EXPECT_TRUE(analyzer.queryProcesses(byUid).value().empty());
        EXPECT_TRUE(analyzer.queryProcesses(byName).value().empty());
    }

    mockProc->createProcFile(pid, "status", "Uid:\t0\t1\t2\t3\n");
    EXPECT_EQ(analyzer.queryProcesses(byUid).value().size(), 1U);
}

TEST_F(NiceAndUnknownTest, UnreadableIoCountersAreMarked) {
    mockProc->buildProcess(pid).create();
    const ProcessAnalyzer analyzer(mockRootPath);
    constexpr auto noWait = std::chrono::milliseconds(0);

    for (const auto& [io, available] : {
             std::pair{"read_bytes: 1\nwrite_bytes: 2\n", true},
             std::pair{"read_bytes: 1\n", false},
             std::pair{"read_bytes: 1\nwrite_bytes: x\n", false},
         }) {
        SCOPED_TRACE(io);
        mockProc->createProcFile(pid, "io", io);
        EXPECT_EQ(analyzer.getProcessDetails(pid).value().ioAvailable, available);
        const auto usages = analyzer.getProcessUsage({pid}, noWait, ProcessUsageMode::diskIo).value();
        ASSERT_EQ(usages.size(), 1U);
        EXPECT_EQ(usages.front().ioAvailable, available);
    }
}

TEST_F(ProcessRecordTest, PreservesTrailingBlankInUnterminatedTitle) {
    mockProc->buildProcess(pid).withName("title").create();
    mockProc->createProcFile(pid, "cmdline", "a b ");

    auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->cmdline, "a b ");
}

TEST_F(ProcessRecordTest, MissingIoFileStillReturnsRecord) {
    mockProc->buildProcess(pid).withName("no-io").create();

    auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->name, "no-io");
    EXPECT_EQ(record->ioReadBytes, 0LL);
    EXPECT_EQ(record->ioWriteBytes, 0LL);
    EXPECT_FALSE(record->ioAvailable);
    EXPECT_FALSE(record->startTimeKnown);
    EXPECT_EQ(record->startTimeUnix, 0LL);
    EXPECT_EQ(record->elapsedSeconds, 0LL);
}

TEST_F(ProcessRecordTest, ElapsedTimeForProcessStartedDaysAgo) {
    using std::chrono::days;
    using std::chrono::hours;
    using std::chrono::system_clock;
    // Half an hour more than whole days, so that a corrected clock changes nothing.
    const auto bootTime = system_clock::to_time_t(system_clock::now() - days{3} - std::chrono::minutes{30});
    mockProc->createFileAt("stat", "btime " + std::to_string(bootTime) + '\n');
    const auto dayAfterBoot = std::chrono::seconds(days{1}).count() * ProcessAnalyzer::getSystemClockTicksPerSecond().value();
    mockProc->buildProcess(pid)
        .withStat({.comm = "long-running", .starttime = static_cast<unsigned long long>(dayAfterBoot)}).create();
    const ProcessAnalyzer analyzer(mockRootPath);

    constexpr long long twoDays = std::chrono::seconds(days{2}).count();
    constexpr long long twoDaysAndAnHour = std::chrono::seconds(days{2} + hours{1}).count();
    const auto record = analyzer.getProcessDetails(pid);
    ASSERT_TRUE(record);
    EXPECT_GE(record->elapsedSeconds, twoDays);
    EXPECT_LT(record->elapsedSeconds, twoDaysAndAnHour);

    const auto records = analyzer.queryProcesses();
    ASSERT_TRUE(records);
    ASSERT_EQ(records->size(), 1U);
    EXPECT_GE(records->front().elapsedSeconds, twoDays);
    EXPECT_LT(records->front().elapsedSeconds, twoDaysAndAnHour);
}

TEST_F(ProcessRecordTest, UnknownUidUsesNumericName) {
    createProcessWithMockUid(pid);

    auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->uid, mockUid);
    EXPECT_EQ(record->username, std::to_string(mockUid));
}

TEST_F(ProcessRecordTest, FailedUserLookupIsNotRemembered) {
    mockUserName = "alice";
    // Failures for other users do not count, and an interrupted lookup starts over at once.
    mockLookupErrors = {EIO, EIO, EINTR, EIO, EIO};
    constexpr int foundPid = 5;
    createProcessWithMockUid(1, 1);
    createProcessWithMockUid(2, 2);
    for (const int id : {3, 4, foundPid}) createProcessWithMockUid(id);

    ProcessFilter filter;
    filter.userFilter = "alice";
    const auto records = ProcessAnalyzer(mockRootPath).queryProcesses(filter);
    ASSERT_TRUE(records.has_value());
    ASSERT_EQ(records->size(), 1U);
    EXPECT_EQ(records->front().pid, foundPid);
}

TEST_F(ProcessRecordTest, ScanLimitsUserLookups) {
    constexpr int processCount = 10;
    for (const int userCount : {1, 2}) {
        SCOPED_TRACE(userCount);
        for (int id = 1; id <= processCount; ++id) createProcessWithMockUid(id, mockUid + (id % userCount));

        for (const auto& [serviceDown, lookupsPerUser] : {std::pair{false, 1}, std::pair{true, 3}}) {
            SCOPED_TRACE(serviceDown ? "service down" : "unknown user");
            mockServiceDown = serviceDown;
            mockLookups = 0;
            const auto records = ProcessAnalyzer(mockRootPath).snapshot();
            mockServiceDown = false;
            ASSERT_TRUE(records.has_value());
            for (int user = 0; user < userCount; ++user) {
                const auto name = std::to_string(mockUid + user);
                EXPECT_EQ(std::ranges::count(*records, name, &ProcessInfo::username), processCount / userCount);
            }
            EXPECT_EQ(mockLookups, userCount * lookupsPerUser);
        }
    }
}

TEST_F(ProcessRecordTest, TopLimitsUserLookupsPerFrame) {
    constexpr int processCount = 5;
    for (int id = 1; id <= processCount; ++id) {
        createProcessWithMockUid(id);
        mockProc->createIo(id, {});
    }
    ParsedArguments args;
    args.command = "top";
    args.selectedColumns = {"user"};
    mockUserName = "alice";
    for (const bool byIo : {false, true}) {
        args.topByIo = byIo;
        if (byIo) args.uidFilter = mockUid;
        args.filtered = byIo;
        for (const bool serviceDown : {false, true}) {
            mockServiceDown = serviceDown;
            mockLookups = 0;
            const auto output = commandOutput(mockRootPath, args);
            mockServiceDown = false;
            EXPECT_EQ(std::ranges::count(output, '\n'), processCount + 2);
            EXPECT_TRUE(output.contains(serviceDown ? std::to_string(mockUid) : mockUserName)) << output;
            EXPECT_EQ(mockLookups, serviceDown ? 3 : 1);
        }
    }
}

TEST_F(ProcessRecordTest, AncestorsShareTheUserLookups) {
    constexpr int processCount = 5;
    for (int id = 1; id <= processCount; ++id) {
        createProcessWithMockUid(id);
        mockProc->createStat(id, {.pid = id, .comm = "mock-user", .ppid = id - 1});
    }
    const auto args = parseCommand({"show", std::to_string(processCount), "--ancestors"});
    ASSERT_TRUE(args);
    mockUserName = "alice";
    for (const bool serviceDown : {false, true}) {
        mockServiceDown = serviceDown;
        mockLookups = 0;
        const auto output = commandOutput(mockRootPath, *args);
        mockServiceDown = false;
        const auto table = output.substr(output.find("Ancestors:"));
        EXPECT_EQ(std::ranges::count(table, '\n'), processCount + 2);
        EXPECT_TRUE(table.contains(serviceDown ? std::to_string(mockUid) : mockUserName)) << table;
        EXPECT_EQ(mockLookups, 1 + (serviceDown ? 3 : 1)) << "Not one for the process and one for all its ancestors";
    }
}

TEST_F(ProcessRecordTest, QueryReusesUserNameAndNextScanSeesRename) {
    const std::string originalName(longUserNameSize, 'a');
    mockUserName = originalName;
    mockLookupErrors = {EINTR};
    createProcessWithMockUid(pid);
    createProcessWithMockUid(otherPid);

    ProcessFilter filter;
    filter.customPredicate = [](const ProcessInfo&) {
        mockUserName = "renamed";
        return true;
    };
    ProcessAnalyzer analyzer(mockRootPath);
    auto records = analyzer.queryProcesses(filter);
    ASSERT_TRUE(records.has_value());
    ASSERT_EQ(records->size(), 2U);
    EXPECT_EQ(records->front().username, originalName);
    EXPECT_EQ(records->back().username, originalName);

    auto nextScan = analyzer.snapshot();
    ASSERT_TRUE(nextScan.has_value());
    ASSERT_EQ(nextScan->size(), 2U);
    EXPECT_EQ(nextScan->front().username, "renamed");
    EXPECT_EQ(nextScan->back().username, "renamed");
}

TEST_F(ProcessRecordTest, GetProcessDetailsKeepsOriginalProcessAfterPidReuse) {
    mockProc->buildProcess(pid).withName("original").withCmdline({"original", "--flag"})
        .withExe("original-exe").create();
    const auto dir = mockRootPath / std::to_string(pid);
    fs::remove(dir / "status");
    ASSERT_EQ(::mkfifo((dir / "status").c_str(), 0600), 0);

    // Keep the status read open until the PID belongs to the replacement.
    const std::jthread replace([&] {
        std::ofstream status(dir / "status");
        fs::rename(dir, mockRootPath / "old");
        mockProc->buildProcess(pid).withName("replacement").withExe("replacement-exe").create();
        status << "Tgid:\t" << pid << '\n';
    });

    const auto record = ProcessAnalyzer(mockRootPath).getProcessDetails(pid);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->name, "original");
    EXPECT_EQ(record->cmdline, "original --flag");
    EXPECT_EQ(record->executablePath, "original-exe");
}

TEST_F(ProcessRecordTest, SnapshotOpensSystemStatOnce) {
    constexpr long long bootTime = 1700000000LL;
    constexpr long long startTicks = 4'320'000'045LL;
    constexpr long pages = 7;
    const auto ticksPerSecond = ::sysconf(_SC_CLK_TCK);
    ASSERT_GT(ticksPerSecond, 0);
    mockProc->createFileAt("stat", "btime " + std::to_string(bootTime) + "\n");
    mockProc->buildProcess(pid).withStat({.comm = "first", .starttime = startTicks, .rss = pages})
        .withStatusField("Uid", "100\t101\t102\t103").create();
    mockProc->buildProcess(otherPid).withName("second").create();

    const utils::ScopedFd notifications(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    ASSERT_GE(notifications.get(), 0);
    // Close events keep consecutive opens from being coalesced into one event.
    ASSERT_GE(::inotify_add_watch(notifications.get(), (mockRootPath / "stat").c_str(),
                                  IN_OPEN | IN_CLOSE_NOWRITE), 0);

    auto records = ProcessAnalyzer(mockRootPath).snapshot();
    ASSERT_TRUE(records.has_value());
    ASSERT_EQ(records->size(), 2U);
    EXPECT_TRUE(records->front().uidKnown);
    EXPECT_EQ(records->front().uid, 100U);
    EXPECT_TRUE(records->front().startTimeKnown);
    EXPECT_EQ(records->front().startTimeTicks, startTicks);
    EXPECT_EQ(records->front().startTimeUnix, bootTime + (startTicks / ticksPerSecond));
    EXPECT_EQ(records->front().residentMemoryKB, pages * ::sysconf(_SC_PAGESIZE) / 1024);
    EXPECT_EQ(records->back().startTimeUnix, bootTime);

    int opens = 0;
    while (true) {
        inotify_event event{};
        const auto size = ::read(notifications.get(), &event, sizeof(event));
        if (size < 0 && errno == EAGAIN) break;
        ASSERT_EQ(size, static_cast<ssize_t>(sizeof(event)));
        if ((event.mask & IN_OPEN) != 0U) ++opens;
    }
    EXPECT_EQ(opens, 1);
}

class HierarchyScanTest : public MockProcTest {
protected:
    static std::vector<pid_t> pidsInOrder(const std::vector<ProcessInfo>& procs) {
        std::vector<pid_t> out;
        out.reserve(procs.size());
        for (const auto& proc : procs) {
            out.push_back(proc.pid);
        }
        return out;
    }
};

TEST_F(HierarchyScanTest, DescendantsFollowBreadthFirstOrder) {
    constexpr int rootPid = 10;
    constexpr int childLow = 20;
    constexpr int childHigh = 30;
    constexpr int grandFromHigh = 35;
    constexpr int grandFromLowA = 40;
    constexpr int grandFromLowB = 50;
    constexpr int greatGrand = 60;
    constexpr int unrelatedPid = 99;

    mockProc->buildProcess(rootPid).withName("root").withParent(0).create();
    mockProc->buildProcess(childLow).withName("child-low").withParent(rootPid).create();
    mockProc->buildProcess(childHigh).withName("child-high").withParent(rootPid).create();
    // grandFromHigh has a smaller PID than grandFromLowA, so BFS order differs from PID order.
    mockProc->buildProcess(grandFromHigh).withName("grand-high").withParent(childHigh).create();
    mockProc->buildProcess(grandFromLowA).withName("grand-low-a").withParent(childLow).create();
    mockProc->buildProcess(grandFromLowB).withName("grand-low-b").withParent(childLow).create();
    // The first grandchild has no children, and the walk goes on behind it.
    mockProc->buildProcess(greatGrand).withName("great-grand").withParent(grandFromLowB).create();
    mockProc->buildProcess(unrelatedPid).withName("unrelated").withParent(0).create();

    auto result = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(rootPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(pidsInOrder(*result),
              (std::vector<pid_t>{childLow, childHigh, grandFromLowA, grandFromLowB,
                                  grandFromHigh, greatGrand}));
}

TEST_F(HierarchyScanTest, DescendantsSkipCycleAndExcludeRoot) {
    constexpr int cycleA = 30;
    constexpr int cycleB = 31;
    constexpr int cycleChild = 32;
    constexpr int selfLoopPid = 40;

    mockProc->buildProcess(cycleA).withName("cycle-a").withParent(cycleB).create();
    mockProc->buildProcess(cycleB).withName("cycle-b").withParent(cycleA).create();
    mockProc->buildProcess(cycleChild).withName("cycle-child").withParent(cycleB).create();
    mockProc->buildProcess(selfLoopPid).withName("self-loop").withParent(selfLoopPid).create();

    ProcessAnalyzer analyzer(mockRootPath);

    auto descendants = analyzer.getAllDescendantProcesses(cycleA);
    ASSERT_TRUE(descendants.has_value());
    EXPECT_EQ(pidsInOrder(*descendants), (std::vector<pid_t>{cycleB, cycleChild}));

    auto selfDescendants = analyzer.getAllDescendantProcesses(selfLoopPid);
    ASSERT_TRUE(selfDescendants.has_value());
    EXPECT_TRUE(selfDescendants->empty());

    auto selfChildren = analyzer.getChildProcesses(selfLoopPid);
    ASSERT_TRUE(selfChildren.has_value());
    EXPECT_TRUE(selfChildren->empty());
}

TEST_F(HierarchyScanTest, InitParentAndChildrenAgree) {
    constexpr int initPid = 1;
    constexpr int servicePid = 100;

    mockProc->buildProcess(initPid).withName("init").withParent(0).create();
    mockProc->buildProcess(servicePid).withName("service").withParent(initPid).create();

    ProcessAnalyzer analyzer(mockRootPath);

    auto parent = analyzer.getParentProcess(servicePid);
    ASSERT_TRUE(parent.has_value());
    EXPECT_EQ(parent->pid, initPid);
    EXPECT_EQ(parent->name, "init");

    auto children = analyzer.getChildProcesses(initPid);
    ASSERT_TRUE(children.has_value());
    EXPECT_EQ(pidsInOrder(*children), (std::vector<pid_t>{servicePid}));

    auto initParent = analyzer.getParentProcess(initPid);
    ASSERT_FALSE(initParent.has_value());
    EXPECT_EQ(initParent.error(),
              utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
}

TEST_F(HierarchyScanTest, DescendantsScanOnce) {
    constexpr int rootPid = 10;
    constexpr int childLow = 20;
    constexpr int childHigh = 30;
    constexpr int grandLow = 40;
    constexpr int grandHigh = 50;

    mockProc->createFileAt("stat", "btime 1700000000\n");
    mockProc->buildProcess(rootPid).withName("root").withParent(0).create();
    mockProc->buildProcess(childLow).withName("child-low").withParent(rootPid).create();
    mockProc->buildProcess(childHigh).withName("child-high").withParent(rootPid).create();
    mockProc->buildProcess(grandLow).withName("grand-low").withParent(childLow).create();
    mockProc->buildProcess(grandHigh).withName("grand-high").withParent(childHigh).create();
    mockProc->buildProcess(60).withName("unrelated").withParent(0).create();

    const utils::ScopedFd notifications(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    ASSERT_GE(notifications.get(), 0);
    const auto watchFile = [&](const char* file) {
        // Close events keep consecutive opens from being coalesced into one event.
        return ::inotify_add_watch(notifications.get(), (mockRootPath / file).c_str(), IN_OPEN | IN_CLOSE_NOWRITE);
    };
    const int folder = watchFile("");
    const int bootTime = watchFile("stat");
    const int unrelated = watchFile("60/stat"); // An unrelated process has no other file read.
    ASSERT_GE(std::min({folder, bootTime, unrelated, watchFile("60/status")}), 0);

    const std::map<int, int> once{{folder, 1}, {bootTime, 1}, {unrelated, 1}};
    std::map<int, int> opens;
    // A program that searches the temporary folder opens this one as well.
    for (int attempts = 5; opens != once && attempts > 0; --attempts) {
        const auto descendants = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(rootPid);
        ASSERT_TRUE(descendants.has_value());
        EXPECT_EQ(pidsInOrder(*descendants),
                  (std::vector<pid_t>{childLow, childHigh, grandLow, grandHigh}));

        opens.clear();
        alignas(inotify_event) std::array<char, 4096> buffer{};
        ssize_t size = 0;
        while ((size = ::read(notifications.get(), buffer.data(), buffer.size())) > 0) {
            inotify_event event{};
            for (std::size_t offset = 0; std::cmp_less(offset, size); offset += sizeof(event) + event.len) {
                std::memcpy(&event, buffer.data() + offset, sizeof(event));
                // An event with a name is about an entry of the folder.
                if (event.len == 0 && (event.mask & IN_OPEN) != 0U) ++opens[event.wd];
            }
        }
        ASSERT_EQ(errno, EAGAIN);
    }
    EXPECT_EQ(opens, once);

    // A root that has ended needs no scan, and an empty result no boot time.
    for (const auto& [root, unneeded] : {std::pair{70, "60/stat"}, std::pair{70, "stat"}, std::pair{grandHigh, "stat"}}) {
        const utils::ScopedFd watch(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
        ASSERT_GE(::inotify_add_watch(watch.get(), (mockRootPath / unneeded).c_str(), IN_OPEN), 0);
        const auto descendants = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(root);
        ASSERT_TRUE(descendants.has_value());
        EXPECT_TRUE(descendants->empty());
        inotify_event event{};
        EXPECT_EQ(::read(watch.get(), &event, sizeof(event)), -1) << root << " opened " << unneeded;
    }
}

TEST_F(HierarchyScanTest, DescendantsLeaveOutReusedPidsAndAdoptedChildren) {
    mockProc->createStat(10, {.pid = 10, .comm = "root", .starttime = 50});
    mockProc->createStat(20, {.pid = 20, .comm = "child of the former root", .ppid = 10, .starttime = 49});
    mockProc->createStat(30, {.pid = 30, .comm = "child", .ppid = 10, .starttime = 50});
    mockProc->createStat(40, {.pid = 40, .comm = "grandchild", .ppid = 30, .starttime = 60});
    mockProc->createStat(50, {.pid = 50, .comm = "grandchild of the former root", .ppid = 20, .starttime = 60});
    mockProc->createStat(60, {.pid = 60, .comm = "adopted", .ppid = 30, .starttime = 60});
    mockProc->createStat(70, {.pid = 70, .comm = "child of the adopted one", .ppid = 60, .starttime = 60});

    // The function opens this file when the tree is known, before it reads the other files of a process.
    const auto boot = mockRootPath / "stat";
    ASSERT_EQ(::mkfifo(boot.c_str(), 0600), 0);
    const std::jthread replace([&] {
        const std::ofstream writer(boot);
        mockProc->createStat(40, {.pid = 40, .comm = "new", .ppid = 30, .starttime = 61});
        mockProc->createStat(60, {.pid = 60, .comm = "adopted", .ppid = 1, .starttime = 60});
    });
    const auto descendants = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(10);
    ASSERT_TRUE(descendants.has_value());
    EXPECT_EQ(pidsInOrder(*descendants), std::vector<pid_t>{30});
}

TEST_F(HierarchyScanTest, DescendantsStayInOrderWhenTheRootAdoptsOne) {
    mockProc->createStat(10, {.pid = 10, .comm = "root"});
    mockProc->createStat(20, {.pid = 20, .comm = "child", .ppid = 10});
    mockProc->createStat(30, {.pid = 30, .comm = "ending child", .ppid = 10});
    mockProc->createStat(40, {.pid = 40, .comm = "grandchild", .ppid = 20});
    mockProc->createStat(50, {.pid = 50, .comm = "adopted", .ppid = 30});
    mockProc->createStat(60, {.pid = 60, .comm = "child", .ppid = 10});
    mockProc->createStat(70, {.pid = 70, .comm = "child of the adopted one", .ppid = 50});

    // The function opens this file when the tree is known, before it reads the other files of a process.
    const auto boot = mockRootPath / "stat";
    ASSERT_EQ(::mkfifo(boot.c_str(), 0600), 0);
    const std::jthread end([&] {
        const std::ofstream writer(boot);
        std::filesystem::remove_all(mockRootPath / "30");
        mockProc->createStat(50, {.pid = 50, .comm = "adopted", .ppid = 10});
    });
    const auto descendants = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(10);
    ASSERT_TRUE(descendants.has_value());
    EXPECT_EQ(pidsInOrder(*descendants), (std::vector<pid_t>{20, 50, 60, 40, 70}));
}

TEST_F(HierarchyScanTest, DescendantsNeedTheRecordOfTheRootAfterTheScan) {
    mockProc->createStat(20, {.pid = 20, .comm = "child", .ppid = 10});
    mockProc->createDirectoryAt("30");
    const auto last = mockRootPath / "30/stat";
    ASSERT_EQ(::mkfifo(last.c_str(), 0600), 0);
    const auto descendantsAfter = [&](const auto& change) {
        mockProc->createStat(10, {.pid = 10, .comm = "root"});
        const std::jthread changer([&] {
            const std::ofstream writer(last);
            change();
        });
        return ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(10);
    };
    // When the root ends, its files are gone from an open directory too.
    for (const char* gone : {"10/stat", "10"}) {
        const auto none = descendantsAfter([&] { std::filesystem::remove_all(mockRootPath / gone); });
        ASSERT_TRUE(none.has_value()) << gone << ": " << none.error().message();
        EXPECT_TRUE(none->empty()) << gone;
    }
    EXPECT_EQ(descendantsAfter([&] { mockProc->createProcFile(10, "stat", "broken"); }),
              std::unexpected(utils::UtilsError::analyzerParsingError));
}

TEST_F(HierarchyScanTest, DescendantsReportDescriptorExhaustionBehindTheTree) {
    mockProc->buildProcess(10).withParent(0).create();
    mockProc->buildProcess(20).withParent(10).create();
    const auto boot = mockRootPath / "stat";
    ASSERT_EQ(::mkfifo(boot.c_str(), 0600), 0);
    EXPECT_EXIT({
        std::thread([&] {
            const std::ofstream writer(boot);
            const rlimit none{};
            if (::setrlimit(RLIMIT_NOFILE, &none) != 0) ::_exit(2);
        }).detach(); // It would wait for ever if nothing read the file.
        const auto descendants = ProcessAnalyzer(mockRootPath).getAllDescendantProcesses(10);
        ::_exit(descendants == std::unexpected(std::errc::too_many_files_open) ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(HierarchyScanTest, UnreadableRootReturnsPermissionDenied) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    constexpr int rootPid = 10;
    constexpr int childPid = 20;
    mockProc->buildProcess(rootPid).withName("root").withParent(0).create();
    mockProc->buildProcess(childPid).withName("child").withParent(rootPid).create();

    const auto rootDir = mockRootPath / std::to_string(rootPid);
    std::filesystem::permissions(rootDir, std::filesystem::perms::none);

    ProcessAnalyzer analyzer(mockRootPath);
    auto children = analyzer.getChildProcesses(rootPid);
    auto descendants = analyzer.getAllDescendantProcesses(rootPid);

    std::filesystem::permissions(rootDir, std::filesystem::perms::owner_all);

    const auto denied = utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    ASSERT_FALSE(children.has_value());
    EXPECT_EQ(children.error(), denied);
    ASSERT_FALSE(descendants.has_value());
    EXPECT_EQ(descendants.error(), denied);
}

TEST_F(HierarchyScanTest, UnlistableProcRootReturnsPermissionDenied) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    constexpr int rootPid = 10;
    constexpr int childPid = 20;
    mockProc->buildProcess(rootPid).withName("root").withParent(0).create();
    mockProc->buildProcess(childPid).withName("child").withParent(rootPid).create();

    // Execute-only lets the root directory check pass while listing mockRootPath fails.
    std::filesystem::permissions(mockRootPath, std::filesystem::perms::owner_exec);

    ProcessAnalyzer analyzer(mockRootPath);
    auto children = analyzer.getChildProcesses(rootPid);
    auto descendants = analyzer.getAllDescendantProcesses(rootPid);

    std::filesystem::permissions(mockRootPath, std::filesystem::perms::owner_all);

    const auto denied = utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    ASSERT_FALSE(children.has_value());
    EXPECT_EQ(children.error(), denied);
    ASSERT_FALSE(descendants.has_value());
    EXPECT_EQ(descendants.error(), denied);
}

TEST(ControlResultTest, MapsErrnoToExpectedResult) {
    const auto cases = std::to_array<std::pair<int, std::error_code>>({
        {ESRCH, utils::make_error_code(utils::UtilsError::analyzerProcessNotFound)},
        {EPERM, utils::make_error_code(utils::UtilsError::analyzerPermissionDenied)},
        {EACCES, utils::make_error_code(utils::UtilsError::analyzerPermissionDenied)},
        {EINVAL, utils::make_error_code(utils::UtilsError::invalidArgument)},
        {ENOMEM, std::make_error_code(std::errc::not_enough_memory)},
    });
    for (const auto& [error, expected] : cases) {
        SCOPED_TRACE(error);
        errno = error;
        EXPECT_EQ(Internal::controlResult(-1), std::unexpected(expected));
    }
    // A call that succeeds leaves errno as an earlier failure set it.
    EXPECT_TRUE(Internal::controlResult(0).has_value());
}
