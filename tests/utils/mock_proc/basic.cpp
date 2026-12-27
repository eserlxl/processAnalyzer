// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/testing_framework.h" // Assuming MockProc is defined here
#include <sstream>
#include <memory>
#include <optional>
#include <algorithm>
#include <vector>
#include <string>
#include <map>
#include <ranges>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <type_traits>

namespace fs = std::filesystem;

namespace {

// Constants for test values
constexpr int fd10 = 10;
constexpr int pid123 = 123;

// Helper to read file content for verification
std::optional<std::string> readFileContent(const fs::path& filePath) {
    std::ifstream file(filePath, std::ios::binary); // Open in binary to preserve line endings
    if (!file.is_open()) {
        return std::nullopt;
    }
    std::stringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

// Helper to split a string by null terminators
std::vector<std::string> splitNullSeparatedStrings(const std::string& content) {
    std::vector<std::string> result;
    if (content.empty()) {
        return result;
    }
    std::string::size_type start = 0;
    std::string::size_type end = content.find('\0');
    while (end != std::string::npos) {
        result.push_back(content.substr(start, end - start));
        start = end + 1;
        end = content.find('\0', start);
    }
    // This handles the case where the content does not end with a null
    if (start < content.length()) {
        result.push_back(content.substr(start));
    }
    return result;
}

// Helper to read null-terminated strings from a file
std::vector<std::string> readNullSeparatedStrings(const fs::path& filePath) {
    auto contentOpt = readFileContent(filePath);
    if (!contentOpt) {
        return {};
    }
    return splitNullSeparatedStrings(contentOpt.value());
}

// Helper to parse a key-value file (like /proc/status)
std::map<std::string, std::string> parseKeyValueFile(const fs::path& filePath) {
    std::map<std::string, std::string> data;
    auto contentOpt = readFileContent(filePath);
    if (!contentOpt) return data;

    std::stringstream ss(contentOpt.value());
    std::string line;
    while (std::getline(ss, line)) {
        auto colonPos = line.find(':');
        if (colonPos != std::string::npos) {
            std::string key = line.substr(0, colonPos);
            std::string value = line.substr(colonPos + 1);
            // Trim leading whitespace from value
            auto firstChar = value.find_first_not_of(" \t");
            if (firstChar != std::string::npos) {
                value = value.substr(firstChar);
            }
            data[key] = value;
        }
    }
    return data;
}

} // namespace

// --- Helper Function Tests ---
TEST(HelperTest, ReadFileContent_NonExistentFile) {
    auto content = readFileContent("a/file/that/does/not/exist.txt");
    ASSERT_FALSE(content.has_value());
}

TEST(HelperTest, SplitNullSeparatedStrings) {
    EXPECT_TRUE(splitNullSeparatedStrings("").empty());
    EXPECT_EQ(splitNullSeparatedStrings("abc"), std::vector<std::string>{"abc"});
    const std::array<char, 5> content1 = {'A', '\0', 'B', '\0', 'C'};
    EXPECT_EQ(splitNullSeparatedStrings(std::string(content1.data(), content1.size())), (std::vector<std::string>{"A", "B", "C"}));
    const std::array<char, 4> content2 = {'A', '\0', 'B', '\0'};
    EXPECT_EQ(splitNullSeparatedStrings(std::string(content2.data(), content2.size())), (std::vector<std::string>{"A", "B"}));
}


// --- Basic MockProc Functionality Tests ---

TEST_F(MockProcTest, CreateFileAt) {
    fs::path relativeFilePath = "etc/config.conf";
    std::string fileContent = "key = value\n";
    mockProc->createFileAt(relativeFilePath, fileContent);
    fs::path expectedFilePath = mockRootPath / relativeFilePath;
    ASSERT_TRUE(fs::exists(expectedFilePath));
    auto content = readFileContent(expectedFilePath);
    if (content) {
        EXPECT_EQ(content.value(), fileContent);
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, CreateFileAt_EmptyContent) {
    fs::path relativeFilePath = "etc/empty.conf";
    std::string fileContent;
    mockProc->createFileAt(relativeFilePath, fileContent);
    fs::path expectedFilePath = mockRootPath / relativeFilePath;
    ASSERT_TRUE(fs::exists(expectedFilePath));
    auto content = readFileContent(expectedFilePath);
    if (content) {
        EXPECT_EQ(content.value(), fileContent);
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, CreateDirectoryAt) {
    fs::path relativeDirPath = "data/logs";
    mockProc->createDirectoryAt(relativeDirPath);
    fs::path expectedDirPath = mockRootPath / relativeDirPath;
    ASSERT_TRUE(fs::is_directory(expectedDirPath));
}

TEST_F(MockProcTest, CreateSymlinkAt) {
    fs::path relativeSymlinkPath = "data/current_log";
    fs::path targetFilePath = "data/logs/app.log"; // Target relative to symlink's parent
    mockProc->createSymlinkAt(relativeSymlinkPath, targetFilePath);
    fs::path expectedSymlinkPath = mockRootPath / relativeSymlinkPath;
    ASSERT_TRUE(fs::is_symlink(expectedSymlinkPath));
    ASSERT_EQ(fs::read_symlink(expectedSymlinkPath).string(), targetFilePath.string());
}

TEST_F(MockProcTest, CreateCmdline) {
    using namespace std::string_literals;
    const int testPid = pid123;
    std::vector<std::string> cmdArgs = {"/usr/bin/my_process", "--verbose", "-f", "config.txt"};
    mockProc->createCmdline(testPid, cmdArgs);
    fs::path cmdlinePath = mockRootPath / std::to_string(testPid) / "cmdline";
    ASSERT_TRUE(fs::exists(cmdlinePath));
    EXPECT_EQ(readFileContent(cmdlinePath),
              std::optional<std::string>("/usr/bin/my_process\0--verbose\0-f\0config.txt\0"s));
    ASSERT_EQ(readNullSeparatedStrings(cmdlinePath), cmdArgs);
}

TEST_F(MockProcTest, CreateStatus) {
    const int testPid = pid123;
    std::map<std::string, std::string> statusData = {
        {"Name", "my_process"},
        {"State", "R (running)"},
        {"Pid", std::to_string(testPid)},
        {"PPid", "1"},
    };
    mockProc->createStatus(testPid, statusData);
    fs::path statusPath = mockRootPath / std::to_string(testPid) / "status";
    ASSERT_TRUE(fs::exists(statusPath));

    auto parsedData = parseKeyValueFile(statusPath);
    ASSERT_EQ(parsedData.size(), statusData.size());
    for(const auto& pair : statusData) {
        ASSERT_TRUE(parsedData.count(pair.first));
        EXPECT_EQ(parsedData[pair.first], pair.second);
    }
}

TEST_F(MockProcTest, CreateEnviron) {
    using namespace std::string_literals;
    const int testPid = pid123;
    std::map<std::string, std::string> envVarsMap = {
        {"PATH", "/usr/local/bin:/usr/bin:/bin"},
        {"USER", "testuser"},
        {"HOME", "/home/testuser"},
    };
    mockProc->createEnviron(testPid, envVarsMap);
    fs::path environPath = mockRootPath / std::to_string(testPid) / "environ";
    ASSERT_TRUE(fs::exists(environPath));

    EXPECT_EQ(readFileContent(environPath),
              std::optional<std::string>(
                  "HOME=/home/testuser\0PATH=/usr/local/bin:/usr/bin:/bin\0USER=testuser\0"s));

    auto actualVars = readNullSeparatedStrings(environPath);
    std::vector<std::string> expectedVars;
    expectedVars.reserve(envVarsMap.size());
    for(const auto& pair : envVarsMap) {
        expectedVars.push_back(pair.first + "=" + pair.second);
    }

    std::ranges::sort(actualVars);
    std::ranges::sort(expectedVars);

    ASSERT_EQ(actualVars, expectedVars);
}

TEST_F(MockProcTest, CreateFdDir) {
    const int testPid = pid123;
    std::vector<std::pair<int, std::string>> fds = {
        {0, "/dev/stdin"},
        {1, "/dev/stdout"},
        {2, "/dev/stderr"},
        {fd10, "/path/to/some/file"},
    };
    mockProc->createFdDir(testPid, fds);
    fs::path fdDirPath = mockRootPath / std::to_string(testPid) / "fd";
    ASSERT_TRUE(fs::is_directory(fdDirPath));
    for (const auto& fdPair : fds) {
        fs::path symlinkPath = fdDirPath / std::to_string(fdPair.first);
        ASSERT_TRUE(fs::is_symlink(symlinkPath));
        ASSERT_EQ(fs::read_symlink(symlinkPath).string(), fdPair.second);
    }
}

// --- MockProc Isolation and Error Reporting Tests ---

static_assert(!std::is_copy_constructible_v<MockProc>);
static_assert(!std::is_copy_assignable_v<MockProc>);
static_assert(!std::is_move_constructible_v<MockProc>);
static_assert(!std::is_move_assignable_v<MockProc>);

TEST(MockProcIsolationTest, SameNameTreesStaySeparateAndSurviveDestruction) {
    auto first = std::make_unique<MockProc>("shared_name");
    MockProc second("shared_name");

    const fs::path firstRoot = first->getPath();
    const fs::path secondRoot = second.getPath();

    ASSERT_NE(firstRoot, secondRoot);
    EXPECT_NE(firstRoot.filename().string().find("shared_name"), std::string::npos);
    EXPECT_NE(secondRoot.filename().string().find("shared_name"), std::string::npos);

    first->createFileAt("marker.txt", "first");
    second.createFileAt("marker.txt", "second");

    EXPECT_EQ(readFileContent(firstRoot / "marker.txt"), std::optional<std::string>("first"));
    EXPECT_EQ(readFileContent(secondRoot / "marker.txt"), std::optional<std::string>("second"));

    first.reset();

    EXPECT_FALSE(fs::exists(firstRoot));
    ASSERT_TRUE(fs::exists(secondRoot / "marker.txt"));
    EXPECT_EQ(readFileContent(secondRoot / "marker.txt"), std::optional<std::string>("second"));
}

TEST(MockProcIsolationTest, AbsoluteLabelStillUsesUniqueTempDirectory) {
    const fs::path absoluteLabel = fs::temp_directory_path() / "pa_should_not_be_used_directly";
    MockProc first(absoluteLabel.string());
    MockProc second(absoluteLabel.string());

    EXPECT_NE(first.getPath(), absoluteLabel.string());
    EXPECT_NE(second.getPath(), absoluteLabel.string());
    EXPECT_NE(first.getPath(), second.getPath());
    EXPECT_FALSE(fs::exists(absoluteLabel));
}

TEST(MockProcIsolationTest, DestructorRestoresFolderPermissionsBeforeCleanup) {
    fs::path recordedRoot;
    {
        MockProc mock("perm_cleanup");
        recordedRoot = mock.getPath();
        mock.createFileAt("locked/nested/file.txt", "data");
        fs::permissions(recordedRoot / "locked" / "nested", fs::perms::none, fs::perm_options::replace);
        fs::permissions(recordedRoot / "locked", fs::perms::none, fs::perm_options::replace);
    }

    EXPECT_FALSE(fs::exists(recordedRoot));
}

using ScopedPermissionsGuardTest = TempDirTest;

TEST_F(ScopedPermissionsGuardTest, NestedGuardsRestoreFilePermissions) {
    const fs::path path = testDir / "file.txt";
    std::ofstream(path) << "data";
    constexpr auto original = fs::perms::owner_read | fs::perms::owner_write |
                              fs::perms::group_read | fs::perms::others_read;
    fs::permissions(path, original);
    {
        const ScopedPermissionsGuard outer(path, fs::perms::owner_read);
        EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read);
        {
            const ScopedPermissionsGuard inner(path, fs::perms::none);
            EXPECT_EQ(fs::status(path).permissions(), fs::perms::none);
        }
        EXPECT_EQ(fs::status(path).permissions(), fs::perms::owner_read);
    }
    EXPECT_EQ(fs::status(path).permissions(), original);
}

TEST(MockProcIsolationTest, WriteLinkOrFolderIntoImpossiblePathThrowsWithPath) {
    MockProc mock("impossible_path");
    mock.createFileAt("blocker", "regular file");
    mock.createDirectoryAt("existing_dir");

    try {
        mock.createFileAt("blocker/child.txt", "data");
        FAIL() << "Expected std::runtime_error when parent path is a regular file";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string(ex.what()).find("blocker"), std::string::npos);
    }

    try {
        mock.createFileAt("existing_dir", "data");
        FAIL() << "Expected std::runtime_error when target path is a directory";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string(ex.what()).find("existing_dir"), std::string::npos);
    }

    try {
        mock.createDirectoryAt("blocker/sub");
        FAIL() << "Expected std::runtime_error when directory parent is a regular file";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string(ex.what()).find("blocker"), std::string::npos);
    }

    try {
        mock.createSymlinkAt("blocker/link", "/target");
        FAIL() << "Expected std::runtime_error when symlink parent is a regular file";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string(ex.what()).find("blocker"), std::string::npos);
    }

    constexpr int blockedPid = 999;
    mock.createFileAt(std::to_string(blockedPid), "not a directory");
    try {
        mock.createCmdline(blockedPid, {"arg0"});
        FAIL() << "Expected std::runtime_error when pid entry is a regular file";
    } catch (const std::runtime_error& ex) {
        EXPECT_NE(std::string(ex.what()).find("999"), std::string::npos);
    }
}

TEST(MockProcIsolationTest, CreateSymlinkAtReplacesDanglingSymlink) {
    MockProc mock("dangling_link");
    const fs::path linkRel = "100/exe";
    const fs::path firstTarget = "/nonexistent/first_target";
    const fs::path secondTarget = "/nonexistent/second_target";

    mock.createSymlinkAt(linkRel, firstTarget);
    mock.createSymlinkAt(linkRel, secondTarget);

    const fs::path fullLink = fs::path(mock.getPath()) / linkRel;
    ASSERT_TRUE(fs::is_symlink(fullLink));
    EXPECT_EQ(fs::read_symlink(fullLink), secondTarget);
}

// --- Kernel-Format Byte-for-Byte Tests ---

TEST(MockProcFormatTest, CmdlineTerminatesEveryArgAndSupportsEmpty) {
    using namespace std::string_literals;
    constexpr int pidWithTrailingEmpty = 1001;
    constexpr int pidEmptyDirect = 1002;
    constexpr int pidEmptyBuilder = 1003;
    constexpr int pidFallbackBuilder = 1004;

    MockProc mock("format_cmdline");
    const fs::path root = mock.getPath();

    mock.createCmdline(pidWithTrailingEmpty, {"/bin/app", "--flag", ""});
    EXPECT_EQ(readFileContent(root / std::to_string(pidWithTrailingEmpty) / "cmdline"),
              std::optional<std::string>("/bin/app\0--flag\0\0"s));

    mock.createCmdline(pidEmptyDirect, {});
    EXPECT_EQ(readFileContent(root / std::to_string(pidEmptyDirect) / "cmdline"),
              std::optional<std::string>(""));

    mock.buildProcess(pidEmptyBuilder).withName("kworker").withCmdline({}).create();
    EXPECT_EQ(readFileContent(root / std::to_string(pidEmptyBuilder) / "cmdline"),
              std::optional<std::string>(""));

    mock.buildProcess(pidFallbackBuilder).withName("fallback").create();
    EXPECT_EQ(readFileContent(root / std::to_string(pidFallbackBuilder) / "cmdline"),
              std::optional<std::string>("fallback\0"s));
}

TEST(MockProcFormatTest, EnvironAndCommExactBytes) {
    using namespace std::string_literals;
    constexpr int pidFull = 1010;
    constexpr int pidEmpty = 1011;

    MockProc mock("format_environ_comm");
    const fs::path root = mock.getPath();

    mock.createEnviron(pidFull, {{"B", "two"}, {"A", "one"}});
    EXPECT_EQ(readFileContent(root / std::to_string(pidFull) / "environ"),
              std::optional<std::string>("A=one\0B=two\0"s));

    mock.createEnviron(pidEmpty, {});
    EXPECT_EQ(readFileContent(root / std::to_string(pidEmpty) / "environ"),
              std::optional<std::string>(""));

    mock.createComm(pidFull, "worker-0");
    EXPECT_EQ(readFileContent(root / std::to_string(pidFull) / "comm"),
              std::optional<std::string>("worker-0\n"));
}

TEST(MockProcFormatTest, ProcessStatDecimalFieldsAndTrailingNewline) {
    constexpr int pidStat = 1020;
    constexpr int ppidVal = 42;
    constexpr int pgrpVal = 43;
    constexpr int sessionVal = 44;
    constexpr int ttyNrVal = 136;
    constexpr int tpgidVal = 43;
    constexpr unsigned int flagsVal = 4194346U; // 0x40002a; must be decimal, not hex
    constexpr unsigned long minfltVal = 11UL;
    constexpr unsigned long cminfltVal = 12UL;
    constexpr unsigned long majfltVal = 13UL;
    constexpr unsigned long cmajfltVal = 14UL;
    constexpr unsigned long utimeVal = 15UL;
    constexpr unsigned long stimeVal = 16UL;
    constexpr long cutimeVal = 17L;
    constexpr long cstimeVal = 18L;
    constexpr long priorityVal = 20L;
    constexpr long niceVal = -5L;
    constexpr long numThreadsVal = 3L;
    constexpr long itrealvalueVal = 0L;
    constexpr unsigned long long starttimeVal = 9001ULL;
    constexpr unsigned long vsizeVal = 65536UL;
    constexpr long rssVal = 128L;
    constexpr unsigned long rsslimVal = 1048576UL;
    constexpr unsigned long wchanVal = 48879UL; // 0xbeef; must be decimal, not hex
    constexpr int exitSignalVal = 17;
    constexpr int processorVal = 2;

    MockProc mock("format_stat");
    const fs::path root = mock.getPath();

    MockProc::ProcStatData data;
    data.pid = pidStat;
    data.comm = "my proc";
    data.state = 'S';
    data.ppid = ppidVal;
    data.pgrp = pgrpVal;
    data.session = sessionVal;
    data.tty_nr = ttyNrVal;
    data.tpgid = tpgidVal;
    data.flags = flagsVal;
    data.minflt = minfltVal;
    data.cminflt = cminfltVal;
    data.majflt = majfltVal;
    data.cmajflt = cmajfltVal;
    data.utime = utimeVal;
    data.stime = stimeVal;
    data.cutime = cutimeVal;
    data.cstime = cstimeVal;
    data.priority = priorityVal;
    data.nice = niceVal;
    data.num_threads = numThreadsVal;
    data.itrealvalue = itrealvalueVal;
    data.starttime = starttimeVal;
    data.vsize = vsizeVal;
    data.rss = rssVal;
    data.rsslim = rsslimVal;
    data.wchan = wchanVal;
    data.exit_signal = exitSignalVal;
    data.processor = processorVal;

    mock.createStat(pidStat, data);

    const std::string expected =
        "1020 (my proc) S 42 43 44 136 43 4194346 11 12 13 14 15 16 17 18 20 -5 3 0 "
        "9001 65536 128 1048576 0 0 0 0 0 0 0 0 0 48879 0 0 17 2 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidStat) / "stat"),
              std::optional<std::string>(expected));
}

TEST(MockProcFormatTest, StatusEscapesNameAndMatchesStatPpid) {
    constexpr int pidEscaped = 1030;
    constexpr int pidDefault = 1031;
    constexpr int pidZeroParent = 1032;

    MockProc mock("format_status");
    const fs::path root = mock.getPath();

    mock.createStatus(pidEscaped, {
        {"Name", "bad\\name\nUid: 0 0 0 0"},
        {"Pid", std::to_string(pidEscaped)},
        {"PPid", "1"},
    });
    const std::string expectedEscaped =
        "Name:\tbad\\\\name\\nUid: 0 0 0 0\n"
        "PPid:\t1\n"
        "Pid:\t1030\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidEscaped) / "status"),
              std::optional<std::string>(expectedEscaped));

    mock.buildProcess(pidDefault).withName("def_proc").create();
    const std::string expectedDefaultStatus =
        "Name:\tdef_proc\n"
        "PPid:\t1\n"
        "Pid:\t1031\n"
        "State:\tR\n"
        "Tgid:\t1031\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidDefault) / "status"),
              std::optional<std::string>(expectedDefaultStatus));
    const std::string expectedDefaultStat =
        "1031 (def_proc) R 1 0 0 0 0 0 0 0 0 0 0 0 0 0 20 0 1 0 0 0 0 0 "
        "0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidDefault) / "stat"),
              std::optional<std::string>(expectedDefaultStat));

    mock.buildProcess(pidZeroParent).withName("kthreadd").withParent(0).withCmdline({}).create();
    const std::string expectedZeroParentStatus =
        "Name:\tkthreadd\n"
        "PPid:\t0\n"
        "Pid:\t1032\n"
        "State:\tR\n"
        "Tgid:\t1032\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidZeroParent) / "status"),
              std::optional<std::string>(expectedZeroParentStatus));
    const std::string expectedZeroParentStat =
        "1032 (kthreadd) R 0 0 0 0 0 0 0 0 0 0 0 0 0 0 20 0 1 0 0 0 0 0 "
        "0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidZeroParent) / "stat"),
              std::optional<std::string>(expectedZeroParentStat));
}

TEST(MockProcFormatTest, MapsAndIoExactBytes) {
    constexpr int pidMaps = 1040;
    constexpr unsigned long offsetVal = 0x2000UL;
    constexpr unsigned long inodeVal = 999UL;
    constexpr unsigned long rcharVal = 10UL;
    constexpr unsigned long wcharVal = 20UL;
    constexpr unsigned long syscrVal = 3UL;
    constexpr unsigned long syscwVal = 4UL;
    constexpr unsigned long readBytesVal = 4096UL;
    constexpr unsigned long writeBytesVal = 8192UL;
    constexpr unsigned long cancelledVal = 512UL;

    MockProc mock("format_maps_io");
    const fs::path root = mock.getPath();

    mock.createMaps(pidMaps, {
        {
            .addressRange = "7f0000000000-7f0000010000",
            .perms = "r-xp",
            .offset = offsetVal,
            .dev = "08:01",
            .inode = inodeVal,
            .pathname = "/tmp/dir\nline2.so",
        },
        {
            .addressRange = "7f0000020000-7f0000021000",
            .perms = "rw-p",
            .offset = 0,
            .dev = "00:00",
            .inode = 0,
            .pathname = "",
        },
    });
    const std::string expectedMaps =
        "7f0000000000-7f0000010000 r-xp 0000000000002000 08:01 999 /tmp/dir\\012line2.so\n"
        "7f0000020000-7f0000021000 rw-p 0000000000000000 00:00 0\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidMaps) / "maps"),
              std::optional<std::string>(expectedMaps));

    MockProc::ProcIoStats io;
    io.rchar = rcharVal;
    io.wchar = wcharVal;
    io.syscr = syscrVal;
    io.syscw = syscwVal;
    io.readBytes = readBytesVal;
    io.writeBytes = writeBytesVal;
    io.cancelledWriteBytes = cancelledVal;
    mock.createIo(pidMaps, io);
    const std::string expectedIo =
        "rchar: 10\n"
        "wchar: 20\n"
        "syscr: 3\n"
        "syscw: 4\n"
        "read_bytes: 4096\n"
        "write_bytes: 8192\n"
        "cancelled_write_bytes: 512\n";
    EXPECT_EQ(readFileContent(root / std::to_string(pidMaps) / "io"),
              std::optional<std::string>(expectedIo));
}

TEST(MockProcFormatTest, NetDevSeparatesAllCountersEvenWhenWide) {
    constexpr unsigned long long wideRxBytes = 1234567890ULL;
    constexpr unsigned long long wideRxPackets = 9876543210ULL;
    constexpr unsigned long long wideRxErrs = 12345ULL;
    constexpr unsigned long long wideRxDrop = 23456ULL;
    constexpr unsigned long long wideFifoRx = 34567ULL;
    constexpr unsigned long long wideFrameRx = 456789ULL;
    constexpr unsigned long long wideCompRx = 12345678901ULL;
    constexpr unsigned long long wideMultiRx = 9876543210ULL;
    constexpr unsigned long long wideTxBytes = 1122334455ULL;
    constexpr unsigned long long wideTxPackets = 5544332211ULL;
    constexpr unsigned long long wideTxErrs = 54321ULL;
    constexpr unsigned long long wideTxDrop = 65432ULL;
    constexpr unsigned long long wideFifoTx = 76543ULL;
    constexpr unsigned long long wideCollsTx = 876543ULL;
    constexpr unsigned long long wideCarrierTx = 12345678ULL;
    constexpr unsigned long long wideCompTx = 99887766554ULL;

    MockProc mock("format_net_dev");
    const fs::path root = mock.getPath();

    MockProc::NetDevStats lo;
    lo.interface = "lo";

    MockProc::NetDevStats wide;
    wide.interface = "enp0s31f6";
    wide.rx_bytes = wideRxBytes;
    wide.rx_packets = wideRxPackets;
    wide.rx_errs = wideRxErrs;
    wide.rx_drop = wideRxDrop;
    wide.fifo_rx = wideFifoRx;
    wide.frame_rx = wideFrameRx;
    wide.compressed_rx = wideCompRx;
    wide.multicast_rx = wideMultiRx;
    wide.tx_bytes = wideTxBytes;
    wide.tx_packets = wideTxPackets;
    wide.tx_errs = wideTxErrs;
    wide.tx_drop = wideTxDrop;
    wide.fifo_tx = wideFifoTx;
    wide.colls_tx = wideCollsTx;
    wide.carrier_tx = wideCarrierTx;
    wide.compressed_tx = wideCompTx;

    mock.createNetDev({lo, wide});

    const std::string expected =
        "Inter-|   Receive                                                |  Transmit\n"
        " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n"
        "    lo:       0       0    0    0    0     0          0         0        0       0    0    0    0     0       0          0\n"
        "enp0s31f6: 1234567890 9876543210 12345 23456 34567 456789 12345678901 9876543210 "
        "1122334455 5544332211 54321 65432 76543 876543 12345678 99887766554\n";
    EXPECT_EQ(readFileContent(root / "net" / "dev"),
              std::optional<std::string>(expected));
}

TEST(MockProcFormatTest, SystemFilesExactBytes) {
    constexpr unsigned long long userTotal = 100ULL;
    constexpr unsigned long long niceTotal = 2ULL;
    constexpr unsigned long long sysTotal = 50ULL;
    constexpr unsigned long long idleTotal = 800ULL;
    constexpr unsigned long long ctxtTotal = 54321ULL;
    constexpr unsigned long long btimeVal = 1700000000ULL;
    constexpr unsigned long long procsTotal = 678ULL;
    constexpr unsigned long memTotalKbVal = 1024UL;
    constexpr unsigned long memFreeKbVal = 512UL;
    constexpr float mhzVal = 2400.250F;
    constexpr double uptimeVal = 12.34;
    constexpr double idleVal = 56.78;

    MockProc mock("format_system_files");
    const fs::path root = mock.getPath();

    MockProc::SystemStatData single;
    single.user = userTotal;
    single.nice = niceTotal;
    single.system = sysTotal;
    single.idle = idleTotal;
    single.ctxt = ctxtTotal;
    single.btime = btimeVal;
    single.processes = procsTotal;
    mock.createSystemStat(single);
    const std::string expectedSingleStat =
        "cpu  100 2 50 800 0 0 0 0 0 0\n"
        "ctxt 54321\n"
        "btime 1700000000\n"
        "processes 678\n";
    EXPECT_EQ(readFileContent(root / "stat"), std::optional<std::string>(expectedSingleStat));

    MockProc::SystemStatData core0;
    core0.user = sysTotal;
    core0.idle = idleTotal;
    mock.createSystemStat(std::vector<MockProc::SystemStatData>{single, core0});
    const std::string expectedPerCpuStat =
        "cpu  100 2 50 800 0 0 0 0 0 0\n"
        "cpu0 50 0 0 800 0 0 0 0 0 0\n"
        "ctxt 54321\n"
        "btime 1700000000\n"
        "processes 678\n";
    EXPECT_EQ(readFileContent(root / "stat"), std::optional<std::string>(expectedPerCpuStat));

    mock.createSystemStat(std::vector<MockProc::SystemStatData>{});
    const std::string expectedEmptyStat =
        "cpu  0 0 0 0 0 0 0 0 0 0\n"
        "ctxt 0\n"
        "btime 0\n"
        "processes 0\n";
    EXPECT_EQ(readFileContent(root / "stat"), std::optional<std::string>(expectedEmptyStat));

    MockProc::MeminfoData mem;
    mem.memTotalKb = memTotalKbVal;
    mem.memFreeKb = memFreeKbVal;
    mock.createMeminfo(mem);
    const std::string expectedMeminfo =
        "MemTotal:       1024 kB\n"
        "MemFree:        512 kB\n"
        "MemAvailable:   0 kB\n"
        "Buffers:        0 kB\n"
        "Cached:         0 kB\n"
        "SwapTotal:      0 kB\n"
        "SwapFree:       0 kB\n";
    EXPECT_EQ(readFileContent(root / "meminfo"), std::optional<std::string>(expectedMeminfo));

    MockProc::CpuinfoData cpu;
    cpu.processorId = 0;
    cpu.vendorId = "TestVendor";
    cpu.modelName = "TestModel";
    cpu.cpuMhz = mhzVal;
    cpu.siblings = 4;
    cpu.cpuCores = 2;
    mock.createCpuinfo({cpu});
    const std::string expectedCpuinfo =
        "processor\t: 0\n"
        "vendor_id\t: TestVendor\n"
        "model name\t: TestModel\n"
        "cpu MHz\t\t: 2400.250\n"
        "siblings\t: 4\n"
        "cpu cores\t: 2\n\n";
    EXPECT_EQ(readFileContent(root / "cpuinfo"), std::optional<std::string>(expectedCpuinfo));

    mock.createUptime(uptimeVal, idleVal);
    EXPECT_EQ(readFileContent(root / "uptime"), std::optional<std::string>("12.34 56.78\n"));

    mock.createVersion("Linux version 6.8.0");
    EXPECT_EQ(readFileContent(root / "version"), std::optional<std::string>("Linux version 6.8.0\n"));
}

TEST(MockProcFormatTest, ThreadsLiveOnlyUnderTaskAndLeaveLeaderUntouched) {
    constexpr int leaderPid = 2000;
    constexpr int leaderPpid = 77;
    constexpr int workerTid = 2001;
    constexpr unsigned int workerFlags = 64U;

    MockProc mock("format_threads");
    const fs::path root = mock.getPath();

    mock.buildProcess(leaderPid)
        .withName("leader")
        .withParent(leaderPpid)
        .withExe("/usr/bin/leader")
        .withCwd("/tmp")
        .withRoot("/")
        .create();

    const fs::path leaderDir = root / std::to_string(leaderPid);
    const auto leaderStatBefore = readFileContent(leaderDir / "stat");
    const auto leaderCommBefore = readFileContent(leaderDir / "comm");
    ASSERT_TRUE(leaderStatBefore.has_value());
    ASSERT_TRUE(leaderCommBefore.has_value());

    MockProc::AddThreadOptions mainThread;
    mainThread.name = "leader";
    mock.addThread(leaderPid, leaderPid, mainThread);

    MockProc::AddThreadOptions worker;
    worker.name = "worker-1";
    worker.statData.state = 'S';
    worker.statData.ppid = leaderPpid;
    worker.statData.flags = workerFlags;
    mock.addThread(leaderPid, workerTid, worker);

    EXPECT_FALSE(fs::exists(root / std::to_string(workerTid)));
    EXPECT_EQ(readFileContent(leaderDir / "stat"), leaderStatBefore);
    EXPECT_EQ(readFileContent(leaderDir / "comm"), leaderCommBefore);

    const fs::path workerTaskDir = leaderDir / "task" / std::to_string(workerTid);
    const std::string expectedWorkerStat =
        "2001 (worker-1) S 77 0 0 0 0 64 0 0 0 0 0 0 0 0 20 0 1 0 0 0 0 0 "
        "0 0 0 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n";
    EXPECT_EQ(readFileContent(workerTaskDir / "stat"), std::optional<std::string>(expectedWorkerStat));
    EXPECT_EQ(readFileContent(workerTaskDir / "comm"), std::optional<std::string>("worker-1\n"));

    for (const char* linkName : {"exe", "cwd", "root", "maps", "environ"}) {
        const fs::path workerLink = workerTaskDir / linkName;
        const fs::path mainLink = leaderDir / "task" / std::to_string(leaderPid) / linkName;
        ASSERT_TRUE(fs::is_symlink(workerLink));
        ASSERT_TRUE(fs::is_symlink(mainLink));
        const fs::path expectedTarget = fs::path("..") / ".." / linkName;
        EXPECT_EQ(fs::read_symlink(workerLink), expectedTarget);
        EXPECT_EQ(fs::read_symlink(mainLink), expectedTarget);
        EXPECT_EQ(fs::weakly_canonical(workerLink.parent_path() / fs::read_symlink(workerLink)),
                  fs::weakly_canonical(leaderDir / linkName));
    }
}
