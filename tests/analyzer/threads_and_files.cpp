// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/process_model.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h" // For MockProc

#include <algorithm>
#include <climits>
#include <deque>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {
constexpr int kPid = 5000;
constexpr int kWorkerTid = 5001;
constexpr int kAbsentPid = 9999;
} // namespace

using EndedProcessTest = MockProcTest;

TEST_F(EndedProcessTest, MissingFileMeansTheProcessEndedOnlyWhenStatIsGone) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createDirectoryAt(std::to_string(kPid));
    const auto check = [&](utils::UtilsError error) {
        const auto missing = std::unexpected(utils::make_error_code(error));
        EXPECT_EQ(analyzer.getProcessEnvironment(kPid), missing);
        EXPECT_EQ(analyzer.getProcessMemoryMaps(kPid), missing);
        EXPECT_EQ(analyzer.getProcessResourceLimits(kPid), missing);
        EXPECT_EQ(analyzer.getProcessCgroupInfo(kPid), missing);
        EXPECT_EQ(analyzer.getProcessCpuAffinity(kPid), missing);
    };
    check(utils::UtilsError::analyzerProcessNotFound);
    const auto details = analyzer.getProcessDetails(kPid);
    ASSERT_FALSE(details);
    EXPECT_EQ(details.error(), utils::UtilsError::analyzerProcessNotFound);
    mockProc->createStat(kPid, {.pid = kPid, .comm = "worker"});
    check(utils::UtilsError::fileNotFound);
}

TEST_F(EndedProcessTest, MissingOrEmptyTaskFolderMeansTheProcessEnded) {
    const ProcessAnalyzer analyzer(mockRootPath);
    mockProc->createDirectoryAt(std::to_string(kPid));
    const auto missing = std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    EXPECT_EQ(analyzer.getProcessThreads(kPid), missing);

    mockProc->createDirectoryAt(std::to_string(kPid) + "/task");
    EXPECT_EQ(analyzer.getProcessThreads(kPid), missing);
}

TEST_F(EndedProcessTest, EndsWhileItsFolderIsOpen) {
    std::optional<ChildProcess> child(std::in_place);
    const auto directory = Internal::ProcessDirectory::open("/proc", child->pid());
    ASSERT_TRUE(directory);
    child.reset(); // From now on, the kernel answers ESRCH for every file of the process.
    EXPECT_EQ(directory->readOwnFile("limits"),
              std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound)));
}

class GetProcessThreadsTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_threads_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    void SetUp() override {
        mockProc->buildProcess(kPid).withName("main").withParent(1).create();
        // addProcess does not populate /proc/<pid>/task; each thread (including
        // the main thread, whose tid equals the pid) is added explicitly.
        MockProc::AddThreadOptions mainThread;
        mainThread.name = "main";
        mockProc->addThread(kPid, kPid, mainThread);
        MockProc::AddThreadOptions worker;
        worker.name = "worker";
        mockProc->addThread(kPid, kWorkerTid, worker);
    }
};

TEST_F(GetProcessThreadsTest, EnumeratesMainAndAddedThread) {
    auto result = analyzer.getProcessThreads(kPid);
    ASSERT_TRUE(result.has_value());
    const auto& threads = result.value();
    ASSERT_EQ(threads.size(), 2U);

    std::vector<pid_t> tids;
    std::string workerName;
    for (const auto& t : threads) {
        tids.push_back(t.tid);
        if (t.tid == kWorkerTid) {
            workerName = t.name;
        }
    }
    std::ranges::sort(tids);
    EXPECT_EQ(tids, (std::vector<pid_t>{kPid, kWorkerTid}));
    EXPECT_EQ(workerName, "worker");
}

TEST_F(GetProcessThreadsTest, WorkerThreadsAreNotPidsAndLeaderStatSurvives) {
    auto pidsResult = analyzer.getPids();
    ASSERT_TRUE(pidsResult.has_value());
    EXPECT_EQ(pidsResult.value(), (std::vector<int>{kPid}));

    auto detailsResult = analyzer.getProcessDetails(kPid);
    ASSERT_TRUE(detailsResult.has_value());
    EXPECT_EQ(detailsResult.value().pid, kPid);
    EXPECT_EQ(detailsResult.value().ppid, 1);
    EXPECT_EQ(detailsResult.value().name, "main");
}

TEST_F(GetProcessThreadsTest, ReadsBothThreadsFromTheOriginalProcessAfterPidReuse) {
    const auto dir = analyzer.getProcPath() / std::to_string(kPid);
    const auto stat = dir / "task" / std::to_string(kPid) / "stat";
    ASSERT_TRUE(fs::remove(stat));
    ASSERT_EQ(::mkfifo(stat.c_str(), 0600), 0);
    const std::jthread replacement([&] {
        // The worker is read only after the main thread's stat reaches EOF.
        std::ofstream first(stat);
        fs::rename(dir, analyzer.getProcPath() / "original");
        mockProc->buildProcess(kPid).create();
        mockProc->addThread(kPid, kWorkerTid, {.statData = {}, .name = "replacement"});
        first << MockProc::ProcStatData{.pid = kPid, .comm = "main"}.toString();
    });

    const auto result = analyzer.getProcessThreads(kPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2U);
    EXPECT_EQ(result->back().name, "worker");
}

class GetOpenFilesTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_files_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    void SetUp() override {
        // A real regular file referenced by an absolute path so the fd target
        // begins with '/' and classifies as a file (the mock root is relative).
        mockProc->createFileAt("realfile", "x");
        const std::string realFile =
            std::filesystem::absolute(std::filesystem::path(mockProc->getPath()) / "realfile").string();

        mockProc->buildProcess(kPid).withName("fileproc").withParent(1)
            .withFd(0, "socket:[12345]")
            .withFd(1, "pipe:[67890]")
            .withFd(2, "anon_inode:[eventfd]")
            .withFd(3, realFile)
            .create();
    }
};

TEST_F(GetOpenFilesTest, ClassifiesFdTypes) {
    auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_TRUE(result.has_value());

    std::map<int, OpenFileType> typeByFd;
    for (const auto& fdInfo : result.value()) {
        typeByFd[fdInfo.fd] = fdInfo.type;
        EXPECT_FALSE(fdInfo.sizeBytes) << fdInfo.path; // The link may name another file on this computer.
    }
    ASSERT_EQ(typeByFd.size(), 4U);
    EXPECT_EQ(typeByFd[0], OpenFileType::socket);
    EXPECT_EQ(typeByFd[1], OpenFileType::pipe);
    EXPECT_EQ(typeByFd[2], OpenFileType::anonInode);
    EXPECT_EQ(typeByFd[3], OpenFileType::file);
}

TEST_F(GetOpenFilesTest, KeepsADescriptorWithAnUnreadableLink) {
    constexpr int unreadableFd = 4;
    mockProc->createProcFile(kPid, "fd/" + std::to_string(unreadableFd), "");

    const auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_TRUE(result.has_value());
    const auto it = std::ranges::find(*result, unreadableFd, &OpenFileDescriptorInfo::fd);
    ASSERT_NE(it, result->end());
    EXPECT_EQ(it->path, "[unknown]");
    EXPECT_EQ(it->type, OpenFileType::unknown);
}

TEST_F(GetOpenFilesTest, AbsentFdDirReturnsError) {
    auto result = analyzer.getProcessOpenFileDetails(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST(OpenDescriptorTest, ListsOnlyOpenDescriptorsWhenInspectingSelf) {
    const utils::ScopedFd caller(::open("/proc/self/fd", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    ASSERT_GE(caller.get(), 0);

    const auto files = ProcessAnalyzer{}.getProcessOpenFileDetails(::getpid());
    ASSERT_TRUE(files.has_value());
    EXPECT_TRUE(std::ranges::contains(*files, caller.get(), &OpenFileDescriptorInfo::fd));
    for (const auto& file : *files) {
        EXPECT_NE(::fcntl(file.fd, F_GETFD), -1) << file.fd;
    }
}

TEST_F(GetProcessThreadsTest, LeavesOutAThreadThatEndsBeforeItIsRead) {
    const auto tasks = analyzer.getProcPath() / std::to_string(kPid) / "task";
    ASSERT_TRUE(fs::remove(tasks / std::to_string(kPid) / "stat"));

    const auto threads = analyzer.getProcessThreads(kPid);
    ASSERT_TRUE(threads.has_value());
    ASSERT_EQ(threads->size(), 1U);
    EXPECT_EQ(threads->front().tid, kWorkerTid);
}

TEST_F(GetProcessThreadsTest, ALockedProcessHasNotEnded) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read locked files";
    const auto dir = analyzer.getProcPath() / std::to_string(kPid);
    const ScopedPermissionsGuard stat(dir / "stat", fs::perms::none);
    const ScopedPermissionsGuard tasks(dir / "task", fs::perms::none);

    EXPECT_EQ(analyzer.getProcessThreads(kPid),
              std::unexpected(utils::make_error_code(utils::UtilsError::permissionDenied)));
}

TEST_F(GetProcessThreadsTest, AbsentPidReturnsError) {
    auto result = analyzer.getProcessThreads(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST(LockedProcTest, LockedTaskFolderReturnsPermissionDenied) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    MockProc mockProc("mock_proc_locked_task");
    mockProc.buildProcess(kPid).create();
    mockProc.addThread(kPid, kPid, MockProc::AddThreadOptions{});
    ProcessAnalyzer analyzer(mockProc.getPath());
    const auto taskPath = analyzer.getProcPath() / std::to_string(kPid) / "task";
    std::filesystem::permissions(taskPath, std::filesystem::perms::none);

    auto result = analyzer.getProcessThreads(kPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
}

TEST(LockedProcTest, LockedFdFolderReturnsPermissionDenied) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    MockProc mockProc("mock_proc_locked_fd");
    mockProc.buildProcess(kPid).create();
    const auto fdDir = std::filesystem::path(std::to_string(kPid)) / "fd";
    mockProc.createDirectoryAt(fdDir);
    ProcessAnalyzer analyzer(mockProc.getPath());
    std::filesystem::permissions(analyzer.getProcPath() / fdDir, std::filesystem::perms::none);

    auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
}

class DescriptorAccessTest : public TempDirTest {};

TEST_F(DescriptorAccessTest, MissingFdFolderReturnsProcessNotFound) {
    MockProc mockProc("descriptor_access_missing_fd");
    mockProc.buildProcess(kPid).create();
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
}

TEST_F(DescriptorAccessTest, EmptyReadableFdFolderReturnsEmptyList) {
    MockProc mockProc("descriptor_access_empty_fd");
    mockProc.buildProcess(kPid).create();
    mockProc.createDirectoryAt(std::filesystem::path(std::to_string(kPid)) / "fd");
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST_F(DescriptorAccessTest, ClassifiesAnonInodeWithoutBrackets) {
    MockProc mockProc("descriptor_access_anon_inode");
    mockProc.buildProcess(kPid).withName("inotifyproc").withParent(1)
        .withFd(4, "anon_inode:inotify")
        .create();
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getProcessOpenFileDetails(kPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(result->front().fd, 4);
    EXPECT_EQ(result->front().path, "anon_inode:inotify");
    EXPECT_EQ(result->front().type, OpenFileType::anonInode);
}

TEST_F(DescriptorAccessTest, LeavesOutDescriptorsClosedDuringTheCall) {
    // With one descriptor, only one of five runs met such a moment.
    constexpr std::size_t openAtOnce = 16;
    const std::jthread opener([](const std::stop_token& stop) {
        while (!stop.stop_requested()) {
            std::deque<utils::ScopedFd> fds;
            while (fds.size() < openAtOnce) fds.emplace_back(::open("/dev/null", O_RDONLY | O_CLOEXEC));
        }
    });
    constexpr int behindTheOthers = 32;
    const utils::ScopedFd first(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    const utils::ScopedFd last(::fcntl(first.get(), F_DUPFD_CLOEXEC, behindTheOthers));
    ASSERT_GE(last.get(), 0);
    const ProcessAnalyzer analyzer;
    constexpr int calls = 2000;
    for (int i = 0; i < calls; ++i) {
        const auto result = analyzer.getProcessOpenFileDetails(::getpid());
        ASSERT_TRUE(result.has_value());
        ASSERT_TRUE(std::ranges::contains(*result, last.get(), &OpenFileDescriptorInfo::fd)) << "call " << i;
        for (const auto& file : *result) {
            ASSERT_NE(file.path, "[unknown]") << "call " << i;
            // Closed between the read of its link and the look at the file, it had the type of nothing.
            if (file.path == "/dev/null") {
                ASSERT_EQ(file.type, OpenFileType::device) << "call " << i;
            }
        }
    }
}

TEST_F(DescriptorAccessTest, SearchGoesOnBehindAPathThatIsTooLong) {
    const std::string name(200, 'd');
    std::deque<utils::ScopedFd> folders;
    folders.emplace_back(::open(testDir.c_str(), O_PATH | O_CLOEXEC));
    for (std::size_t length = 0; length <= PATH_MAX; length += name.size()) {
        ASSERT_EQ(::mkdirat(folders.back().get(), name.c_str(), 0700), 0);
        folders.emplace_back(::openat(folders.back().get(), name.c_str(), O_PATH | O_CLOEXEC));
    }
    std::error_code ec;
    static_cast<void>(std::filesystem::read_symlink("/proc/self/fd/" + std::to_string(folders.back().get()), ec));
    if (ec != std::errc::filename_too_long) GTEST_SKIP() << "The kernel gives the target of a path of any length";

    ProcessFilter filter;
    filter.pidFilter = ::getpid();
    // The kernel gives a path without links and dots, whatever TMPDIR says.
    filter.openFileContains = (testDir.filename() / "last").string();
    const utils::ScopedFd last(::open((testDir / "last").c_str(), O_CREAT | O_RDONLY | O_CLOEXEC, 0600));
    ASSERT_GT(last.get(), folders.back().get());

    const auto matches = ProcessAnalyzer{}.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    EXPECT_EQ(matches->size(), 1U);
}

TEST_F(DescriptorAccessTest, ClassifiesUnixSocketOpenedWithOPath) {
    const auto path = testDir / "socket";
    ASSERT_EQ(::mknod(path.c_str(), S_IFSOCK | 0600, 0), 0);
    const utils::ScopedFd fd(::open(path.c_str(), O_PATH | O_CLOEXEC));
    ASSERT_GE(fd.get(), 0);

    const auto result = ProcessAnalyzer{}.getProcessOpenFileDetails(::getpid());
    ASSERT_TRUE(result.has_value());
    const auto it = std::ranges::find(*result, fd.get(), &OpenFileDescriptorInfo::fd);
    ASSERT_NE(it, result->end());
    EXPECT_EQ(it->type, OpenFileType::socket);
}

TEST_F(DescriptorAccessTest, ClassifiesDeletedRegularFileAsFile) {
    const auto filePath = testDir / "deleted_regular";
    const int rawFd = ::open(filePath.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    ASSERT_GE(rawFd, 0);
    utils::ScopedFd fd(rawFd);
    ASSERT_EQ(::unlink(filePath.c_str()), 0);

    ProcessAnalyzer analyzer("/proc");
    for (const std::string_view content : {"", "some bytes"}) {
        ASSERT_EQ(::write(fd.get(), content.data(), content.size()), std::ssize(content));
        const auto result = analyzer.getProcessOpenFileDetails(getpid());
        ASSERT_TRUE(result.has_value());

        const auto it = std::ranges::find(*result, fd.get(), &OpenFileDescriptorInfo::fd);
        ASSERT_NE(it, result->end());
        EXPECT_EQ(it->type, OpenFileType::file);
        EXPECT_NE(it->path.find("(deleted)"), std::string::npos);
        EXPECT_EQ(it->sizeBytes, content.size());
    }
}

TEST_F(DescriptorAccessTest, NamespaceHasNoSize) {
    const utils::ScopedFd fd(::open("/proc/self/ns/mnt", O_RDONLY | O_CLOEXEC));
    ASSERT_GE(fd.get(), 0);

    const auto result = ProcessAnalyzer{}.getProcessOpenFileDetails(::getpid());
    ASSERT_TRUE(result.has_value());
    const auto it = std::ranges::find(*result, fd.get(), &OpenFileDescriptorInfo::fd);
    ASSERT_NE(it, result->end());
    EXPECT_TRUE(it->path.starts_with("mnt:[")) << it->path;
    EXPECT_FALSE(it->sizeBytes);
}

TEST_F(DescriptorAccessTest, TypesByOpenDescriptorNotLinkText) {
    const auto dirPath = testDir / "open_dir";
    ASSERT_TRUE(std::filesystem::create_directory(dirPath));
    const int rawDirFd = ::open(dirPath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    ASSERT_GE(rawDirFd, 0);
    utils::ScopedFd dirFd(rawDirFd);
    ASSERT_TRUE(std::filesystem::remove(dirPath));

    std::error_code ec;
    const auto linkText = std::filesystem::read_symlink(
        std::filesystem::path("/proc/self/fd") / std::to_string(dirFd.get()), ec);
    ASSERT_FALSE(ec) << ec.message();
    {
        std::ofstream unrelated(linkText);
        ASSERT_TRUE(unrelated.is_open());
        unrelated << "unrelated";
    }
    ASSERT_TRUE(std::filesystem::is_regular_file(linkText));

    ProcessAnalyzer analyzer("/proc");
    auto result = analyzer.getProcessOpenFileDetails(getpid());
    ASSERT_TRUE(result.has_value());

    const auto it = std::ranges::find_if(*result, [&](const OpenFileDescriptorInfo& info) {
        return info.fd == dirFd.get();
    });
    ASSERT_NE(it, result->end());
    EXPECT_EQ(it->type, OpenFileType::other);
    EXPECT_FALSE(it->sizeBytes);
}

TEST_F(DescriptorAccessTest, ClassifiesUnprefixedFifoAndRelativeFile) {
    const auto fifoPath = testDir / "unprefixed_fifo";
    ASSERT_EQ(::mkfifo(fifoPath.c_str(), 0600), 0);
    const int rawFifoFd = ::open(fifoPath.c_str(), O_RDWR | O_CLOEXEC);
    ASSERT_GE(rawFifoFd, 0);
    utils::ScopedFd fifoFd(rawFifoFd);
    ASSERT_EQ(::unlink(fifoPath.c_str()), 0);

    ProcessAnalyzer procAnalyzer("/proc");
    auto procResult = procAnalyzer.getProcessOpenFileDetails(getpid());
    ASSERT_TRUE(procResult.has_value());
    const auto fifoIt = std::ranges::find_if(*procResult, [&](const OpenFileDescriptorInfo& info) {
        return info.fd == fifoFd.get();
    });
    ASSERT_NE(fifoIt, procResult->end());
    EXPECT_EQ(fifoIt->type, OpenFileType::pipe);

    constexpr int kRelativeFd = 5;
    constexpr int kDanglingFd = 6;
    MockProc mockProc("descriptor_access_relative_file");
    mockProc.createFileAt(std::filesystem::path(std::to_string(kPid)) / "target", "x");
    mockProc.buildProcess(kPid).withName("relproc").withParent(1)
        .withFd(kRelativeFd, "../target")
        .withFd(kDanglingFd, "/no/such/path/in/mock")
        .create();
    ProcessAnalyzer mockAnalyzer(mockProc.getPath());
    auto mockResult = mockAnalyzer.getProcessOpenFileDetails(kPid);
    ASSERT_TRUE(mockResult.has_value());

    std::map<int, OpenFileType> typeByFd;
    for (const auto& info : *mockResult) {
        typeByFd[info.fd] = info.type;
    }
    ASSERT_EQ(typeByFd.size(), 2U);
    EXPECT_EQ(typeByFd[kRelativeFd], OpenFileType::file);
    EXPECT_EQ(typeByFd[kDanglingFd], OpenFileType::other);
}

using RecordNumbersTest = MockProcTest;

TEST_F(RecordNumbersTest, RejectsInvalidThreadTicks) {
    const ProcessAnalyzer analyzer(mockRootPath);
    const std::string prefix = "5001 (worker) S 1 0 0 -1 -1 0 0 0 0 0 ";
    for (const auto* times : {"18446744073709551615 1", "1 -1", "1 100abc"}) {
        SCOPED_TRACE(times);
        mockProc->createProcFile(kPid, "task/5001/stat", prefix + times + '\n');
        EXPECT_EQ(analyzer.getProcessThreads(kPid),
                  std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError)));
    }
}

TEST(GetProcessThreadsCpuTicks, ReadsUtimeAndStimeNotPriorityAndNice) {
    constexpr int kTestPid = 6000;
    constexpr int kTestTid = 6001;
    constexpr unsigned long kUtime = 4200UL;
    constexpr unsigned long kStime = 1800UL;

    MockProc mockProc("mock_proc_thread_cpu_ticks");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kTestPid).withName("main").withParent(1).create();

    MockProc::AddThreadOptions opts;
    opts.name = "worker";
    opts.statData.utime = kUtime;
    opts.statData.stime = kStime;
    mockProc.addThread(kTestPid, kTestTid, opts);

    auto result = analyzer.getProcessThreads(kTestPid);
    ASSERT_TRUE(result.has_value());

    const auto& threads = result.value();
    auto it = std::ranges::find_if(threads, [](const ThreadInfo& t) { return t.tid == kTestTid; });
    ASSERT_NE(it, threads.end());
    EXPECT_EQ(it->cpuUserTimeTicks, static_cast<long long>(kUtime));
    EXPECT_EQ(it->cpuKernelTimeTicks, static_cast<long long>(kStime));
}

// A thread whose stat has no parentheses is still listed, with the name "Unknown"
// and the default state "?". A process with such a stat is rejected.
TEST(GetProcessThreadsMalformedStat, ParensLessStatYieldsUnknownNameAndDefaultState) {
    constexpr int kTestPid = 6100;
    constexpr int kBadTid = 6101;

    MockProc mockProc("mock_proc_thread_malformed_stat");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kTestPid).withName("main").withParent(1).create();
    // A well-formed main thread establishes the task/ directory...
    MockProc::AddThreadOptions mainThread;
    mainThread.name = "main";
    mockProc.addThread(kTestPid, kTestPid, mainThread);
    // ...then a sibling thread whose stat has a comm with no parentheses.
    mockProc.createFileAt(std::filesystem::path(std::to_string(kTestPid)) / "task" /
                              std::to_string(kBadTid) / "stat",
                          std::to_string(kBadTid) + " comm-without-parens R 1 2 3\n");

    auto result = analyzer.getProcessThreads(kTestPid);
    ASSERT_TRUE(result.has_value());

    const auto& threads = result.value();
    auto it = std::ranges::find_if(threads, [](const ThreadInfo& t) { return t.tid == kBadTid; });
    ASSERT_NE(it, threads.end());
    EXPECT_EQ(it->name, "Unknown");
    EXPECT_EQ(it->state, "?");
}
