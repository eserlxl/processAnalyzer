// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "gtest/gtest.h"
#include "utils/testing_framework.h" // Assuming MockProc is defined here
#include <sstream>
#include <optional>
#include <vector>
#include <string>
#include <map>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

// Constants for test values
constexpr unsigned long mapOffset = 0x1000;
constexpr unsigned long inode = 12345;
constexpr unsigned long ioRchar = 1000;
constexpr unsigned long ioWchar = 2000;
constexpr unsigned long ioReadBytes = 500;
constexpr unsigned long ioWriteBytes = 1500;
constexpr unsigned long ioSmallRchar = 100;
constexpr unsigned long ioSmallWchar = 200;
constexpr int pid123 = 123;
constexpr unsigned long utime100 = 100;
constexpr unsigned long stime50 = 50;
constexpr unsigned long vsize = 1234567;
constexpr unsigned long rss1000 = 1000;
constexpr unsigned long utime10 = 10;
constexpr unsigned long stime20 = 20;
constexpr int ppid10 = 10;
constexpr unsigned long utime123 = 123;
constexpr unsigned long stime45 = 45;
constexpr int ppid50 = 50;
constexpr unsigned long ioRchar5000 = 5000;
constexpr unsigned long ioWriteBytes10000 = 10000;
constexpr int fd10 = 10;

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

} // namespace

// --- Advanced Process Features Tests ---

TEST_F(MockProcTest, CreateExeSymlink) {
    const int testPid = 100;
    fs::path target = "/usr/bin/my_app";
    mockProc->createSymlinkAt(std::to_string(testPid) + "/exe", target);
    fs::path symlinkPath = mockRootPath / std::to_string(testPid) / "exe";
    ASSERT_TRUE(fs::is_symlink(symlinkPath));
    ASSERT_EQ(fs::read_symlink(symlinkPath), target);
}

TEST_F(MockProcTest, CreateCwdSymlink) {
    const int testPid = 101;
    fs::path target = "/home/user/project";
    mockProc->createSymlinkAt(std::to_string(testPid) + "/cwd", target);
    fs::path symlinkPath = mockRootPath / std::to_string(testPid) / "cwd";
    ASSERT_TRUE(fs::is_symlink(symlinkPath));
    ASSERT_EQ(fs::read_symlink(symlinkPath), target);
}

TEST_F(MockProcTest, CreateRootSymlink) {
    const int testPid = 102;
    fs::path target = "/";
    mockProc->createSymlinkAt(std::to_string(testPid) + "/root", target);
    fs::path symlinkPath = mockRootPath / std::to_string(testPid) / "root";
    ASSERT_TRUE(fs::is_symlink(symlinkPath));
    ASSERT_EQ(fs::read_symlink(symlinkPath), target);
}

TEST_F(MockProcTest, CreateComm) {
    const int testPid = 103;
    std::string commName = "my_daemon";
    mockProc->createComm(testPid, commName);
    fs::path commPath = mockRootPath / std::to_string(testPid) / "comm";
    ASSERT_TRUE(fs::exists(commPath));
    auto content = readFileContent(commPath);
    if (content) {
        EXPECT_EQ(content.value(), commName + "\n");
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, ProcMapEntryToString) {
    MockProc::ProcMapEntry entry = {
        .addressRange = "7f000000-7f010000",
        .perms = "r-xp",
        .offset = mapOffset,
        .dev = "08:01",
        .inode = inode,
        .pathname = "/usr/lib/mylib.so",
    };
    std::string expected = "7f000000-7f010000 r-xp 0000000000001000 08:01 12345 /usr/lib/mylib.so";
    ASSERT_EQ(entry.toString(), expected);
}

TEST_F(MockProcTest, CreateMaps) {
    const int testPid = 104;
    std::vector<MockProc::ProcMapEntry> entries = {
        {
            .addressRange = "7f000000-7f010000",
            .perms = "r-xp",
            .offset = mapOffset,
            .dev = "08:01",
            .inode = inode,
            .pathname = "/usr/lib/mylib.so",
        },
        {
            .addressRange = "7f010000-7f020000",
            .perms = "rw-p",
            .offset = 0x0,
            .dev = "00:00",
            .inode = 0,
            .pathname = "[anon_heap]",
        },
    };
    mockProc->createMaps(testPid, entries);
    fs::path mapsPath = mockRootPath / std::to_string(testPid) / "maps";
    ASSERT_TRUE(fs::exists(mapsPath));
    auto content = readFileContent(mapsPath);
    if (content) {
        std::string expectedContent = entries[0].toString() + "\n" + entries[1].toString() + "\n";
        EXPECT_EQ(content.value(), expectedContent);
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, ProcIoStatsToString) {
    MockProc::ProcIoStats stats;
    stats.rchar = ioRchar;
    stats.wchar = ioWchar;
    stats.readBytes = ioReadBytes;
    stats.writeBytes = ioWriteBytes;
    std::string expected = 
        "rchar: 1000\n"
        "wchar: 2000\n"
        "syscr: 0\n"
        "syscw: 0\n"
        "read_bytes: 500\n"
        "write_bytes: 1500\n"
        "cancelled_write_bytes: 0\n";
    ASSERT_EQ(stats.toString(), expected);
}

TEST_F(MockProcTest, CreateIo) {
    const int testPid = 105;
    MockProc::ProcIoStats stats;
    stats.rchar = ioSmallRchar;
    stats.wchar = ioSmallWchar;
    mockProc->createIo(testPid, stats);
    fs::path ioPath = mockRootPath / std::to_string(testPid) / "io";
    ASSERT_TRUE(fs::exists(ioPath));
    auto content = readFileContent(ioPath);
    if (content) {
        EXPECT_EQ(content.value(), stats.toString());
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, ProcStatDataToString) {
    constexpr unsigned int testFlags = 42U;
    constexpr unsigned long testWchan = 48879UL;
    constexpr size_t flagsIndex = 8;
    constexpr size_t wchanIndex = 34;

    MockProc::ProcStatData data;
    data.pid = pid123;
    data.comm = "test_proc";
    data.state = 'S';
    data.ppid = 1;
    data.flags = testFlags;
    data.utime = utime100;
    data.stime = stime50;
    data.vsize = vsize;
    data.rss = rss1000;
    data.wchan = testWchan;

    std::string statContent = data.toString();
    ASSERT_FALSE(statContent.empty());
    EXPECT_EQ(statContent.back(), '\n');
    
    std::vector<std::string> parts;
    std::stringstream ss(statContent);
    std::string part;
    while (ss >> part) {
        parts.push_back(part);
    }
    
    ASSERT_EQ(parts.size(), 52); 
    ASSERT_EQ(std::stoi(parts[0]), data.pid);
    ASSERT_EQ(parts[1], "(" + data.comm + ")");
    ASSERT_EQ(parts[2][0], data.state);
    ASSERT_EQ(std::stoi(parts[3]), data.ppid);
    ASSERT_EQ(parts[flagsIndex], "42");
    ASSERT_EQ(std::stoul(parts[13]), data.utime);
    ASSERT_EQ(std::stoul(parts[14]), data.stime);
    ASSERT_EQ(std::stoul(parts[22]), data.vsize);
    ASSERT_EQ(std::stol(parts[23]), data.rss);
    ASSERT_EQ(parts[wchanIndex], "48879");
}

TEST_F(MockProcTest, CreateStat) {
    const int testPid = 106;
    MockProc::ProcStatData data;
    data.pid = testPid;
    data.comm = "my_test";
    data.state = 'R';
    data.ppid = 1;
    data.utime = utime10;
    data.stime = stime20;

    mockProc->createStat(testPid, data);
    fs::path statPath = mockRootPath / std::to_string(testPid) / "stat";
    ASSERT_TRUE(fs::exists(statPath));
    auto content = readFileContent(statPath);
    if (content) {
        EXPECT_EQ(content.value(), data.toString());
    } else {
        FAIL() << "Expected to read file content.";
    }
}

// --- New addProcess tests ---

TEST_F(MockProcTest, AddProcessMinimal) {
    const int testPid = 200;
    MockProc::AddProcessOptions options;
    options.name = "min_proc";

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "status"));
    auto statusContent = readFileContent(pidPath / "status");
    if (statusContent) {
        EXPECT_TRUE(statusContent.value().contains("Name:\tmin_proc"));
    } else {
        FAIL() << "Expected to read file content.";
    }
    
    ASSERT_TRUE(fs::exists(pidPath / "comm"));
    auto commContent = readFileContent(pidPath / "comm");
    if (commContent) {
        EXPECT_EQ(commContent.value(), "min_proc\n");
    } else {
        FAIL() << "Expected to read file content.";
    }

    // Cmdline should exist and contain the name as fallback
    ASSERT_TRUE(fs::exists(pidPath / "cmdline"));
    std::vector<std::string> expectedCmdline = {"min_proc"};
    ASSERT_EQ(readNullSeparatedStrings(pidPath / "cmdline"), expectedCmdline);
}

TEST_F(MockProcTest, AddProcessWithCmdline) {
    const int testPid = 201;
    MockProc::AddProcessOptions options;
    options.name = "cmd_proc";
    options.cmdlineArgs = {"/path/to/cmd_proc", "--config", "file.conf"};

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "cmdline"));
    ASSERT_EQ(readNullSeparatedStrings(pidPath / "cmdline"), options.cmdlineArgs);
}

TEST_F(MockProcTest, AddProcessWithCmdlineFallbackToName) {
    using namespace std::string_literals;
    const int testPid = 202;
    MockProc::AddProcessOptions options;
    options.name = "cmd_fallback";
    
    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "cmdline"));
    EXPECT_EQ(readFileContent(pidPath / "cmdline"), std::optional<std::string>("cmd_fallback\0"s));
    ASSERT_EQ(readNullSeparatedStrings(pidPath / "cmdline"), std::vector<std::string>{"cmd_fallback"});
}

TEST_F(MockProcTest, AddProcessWithSymlinks) {
    const int testPid = 203;
    MockProc::AddProcessOptions options;
    options.name = "sym_proc";
    options.exePath = "/usr/bin/sym_app";
    options.cwdPath = "/tmp/working";
    options.rootPath = "/chroot/env";

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::is_symlink(pidPath / "exe"));
    ASSERT_EQ(fs::read_symlink(pidPath / "exe"), options.exePath);
    ASSERT_TRUE(fs::is_symlink(pidPath / "cwd"));
    ASSERT_EQ(fs::read_symlink(pidPath / "cwd"), options.cwdPath);
    ASSERT_TRUE(fs::is_symlink(pidPath / "root"));
    ASSERT_EQ(fs::read_symlink(pidPath / "root"), options.rootPath);
}

TEST_F(MockProcTest, AddProcessWithEnviron) {
    const int testPid = 204;
    MockProc::AddProcessOptions options;
    options.name = "env_proc";
    options.environVars = {{"LANG", "C"}, {"TERM", "xterm"}};

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "environ"));
    auto environContent = readFileContent(pidPath / "environ");
    if (environContent) {
        EXPECT_TRUE(environContent.value().contains("LANG=C"));
        EXPECT_TRUE(environContent.value().contains("TERM=xterm"));
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, AddProcessWithFdDir) {
    const int testPid = 205;
    MockProc::AddProcessOptions options;
    options.name = "fd_proc";
    options.fds = {{0, "/dev/null"}, {fd10, "/var/log/my.log"}};

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::is_directory(pidPath / "fd"));
    ASSERT_TRUE(fs::is_symlink(pidPath / "fd" / "0"));
    ASSERT_EQ(fs::read_symlink(pidPath / "fd" / "0"), "/dev/null");
    ASSERT_TRUE(fs::is_symlink(pidPath / "fd" / "10"));
    ASSERT_EQ(fs::read_symlink(pidPath / "fd" / "10"), "/var/log/my.log");
}

TEST_F(MockProcTest, AddProcessWithIoStats) {
    const int testPid = 206;
    MockProc::AddProcessOptions options;
    options.name = "io_proc";
    options.ioStats = {.rchar = ioRchar5000, .writeBytes = ioWriteBytes10000};

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "io"));
    auto content = readFileContent(pidPath / "io");
    if (content) {
        EXPECT_TRUE(content.value().contains("rchar: 5000"));
        EXPECT_TRUE(content.value().contains("write_bytes: 10000"));
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, AddProcessWithStatData) {
    const int testPid = 207;
    MockProc::AddProcessOptions options;
    options.name = "stat_proc";
    options.statData.pid = testPid;
    options.statData.comm = "stat_proc_comm";
    options.statData.state = 'S';
    options.statData.ppid = ppid10;
    options.statData.utime = utime123;
    options.statData.stime = stime45;

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "stat"));
    auto statContent = readFileContent(pidPath / "stat");
    if (statContent) {
        EXPECT_TRUE(statContent.value().contains(std::to_string(testPid) + " (stat_proc_comm) S 10 "));
        EXPECT_TRUE(statContent.value().contains(" 123 45 "));
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, AddProcessWithPopulateDefaultStat) {
    const int testPid = 208;
    MockProc::AddProcessOptions options;
    options.name = "default_stat_proc";
    options.populateDefaultStat = true;

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::is_directory(pidPath));
    ASSERT_TRUE(fs::exists(pidPath / "stat"));
    auto statContent = readFileContent(pidPath / "stat");
    if (statContent) {
        EXPECT_TRUE(statContent.value().contains(std::to_string(testPid) + " (default_stat_proc) "));
        EXPECT_TRUE(statContent.value().contains(" (default_stat_proc) R "));
    } else {
        FAIL() << "Expected to read file content.";
    }
}

TEST_F(MockProcTest, AddProcessCombinedOptions) {
    const int testPid = 209;
    MockProc::AddProcessOptions options;
    options.name = "combined_proc";
    options.cmdlineArgs = {"/usr/bin/combined", "-v"};
    options.exePath = "/usr/bin/combined_exe";
    options.cwdPath = "/home/test";
    options.environVars = {{"LANG", "C"}, {"TERM", "xterm"}};
    options.fds = {{1, "/dev/stdout"}};
    options.ioStats = {.rchar = 1};
    options.statData.pid = testPid;
    options.statData.comm = "combined_comm";
    options.statData.state = 'Z'; 
    options.populateDefaultStat = true;

    mockProc->addProcess(testPid, options);

    fs::path pidPath = mockRootPath / std::to_string(testPid);
    ASSERT_TRUE(fs::exists(pidPath));

    ASSERT_EQ(readNullSeparatedStrings(pidPath / "cmdline"), options.cmdlineArgs);
    ASSERT_EQ(fs::read_symlink(pidPath / "exe"), options.exePath);
    ASSERT_EQ(fs::read_symlink(pidPath / "cwd"), options.cwdPath);
    
    auto environContent = readFileContent(pidPath / "environ");
    if (environContent) {
        EXPECT_TRUE(environContent.value().contains("LANG=C"));
        EXPECT_TRUE(environContent.value().contains("TERM=xterm"));
    } else {
        FAIL() << "Expected to read file content.";
    }

    ASSERT_TRUE(fs::is_symlink(pidPath / "fd" / "1"));
    ASSERT_EQ(fs::read_symlink(pidPath / "fd" / "1"), "/dev/stdout");
    
    auto ioContent = readFileContent(pidPath / "io");
    if (ioContent) {
        EXPECT_TRUE(ioContent.value().contains("rchar: 1"));
    } else {
        FAIL() << "Expected to read file content.";
    }
    
    auto statContent = readFileContent(pidPath / "stat");
    if (statContent) {
        EXPECT_TRUE(statContent.value().contains(std::to_string(testPid) + " (combined_comm) Z "));
    } else {
        FAIL() << "Expected to read file content.";
    }

    ASSERT_TRUE(fs::exists(pidPath / "comm"));
    auto commContent = readFileContent(pidPath / "comm");
    if (commContent) {
        EXPECT_EQ(commContent.value(), options.name + "\n");
    } else {
        FAIL() << "Expected to read file content.";
    }
}

// --- System Statistics and Builder API Tests ---

TEST_F(MockProcTest, ProcessBuilderFluentApi) {
    const int pid = 300;
    mockProc->buildProcess(pid)
        .withName("fluent_proc")
        .withParent(ppid50)
        .withCmdline({"/bin/fluent", "--mode=fast"})
        .create();

    fs::path pidPath = mockRootPath / std::to_string(pid);
    ASSERT_TRUE(fs::exists(pidPath));
    auto commContent = readFileContent(pidPath / "comm");
    if (commContent) {
        EXPECT_EQ(commContent.value(), "fluent_proc\n");
    } else {
        FAIL() << "Expected to read file content.";
    }
    
    auto statContent = readFileContent(pidPath / "stat");
    if (statContent) {
        EXPECT_TRUE(statContent.value().contains(" 50 "));
    } else {
        FAIL() << "Expected to read file content.";
    }
    
    std::vector<std::string> expectedCmd = {"/bin/fluent", "--mode=fast"};
    ASSERT_EQ(readNullSeparatedStrings(pidPath / "cmdline"), expectedCmd);
}

TEST_F(MockProcTest, ProcessBuilderWithMaps) {
    const int pid = 301;
    mockProc->buildProcess(pid)
        .withName("mapped_proc")
        .withMap({.addressRange="1000-2000", .perms="r-xp", .pathname="/lib/libc.so"})
        .create();
    
    fs::path mapsPath = mockRootPath / std::to_string(pid) / "maps";
    ASSERT_TRUE(fs::exists(mapsPath));
    auto mapsContent = readFileContent(mapsPath);
    if (mapsContent) {
        EXPECT_TRUE(mapsContent.value().contains("1000-2000 r-xp"));
        EXPECT_TRUE(mapsContent.value().contains("/lib/libc.so"));
    } else {
        FAIL() << "Expected to read file content.";
    }
}

using ProcessBuilderTest = MockProcTest;

TEST_F(ProcessBuilderTest, ExplicitEmptyInputsWriteFiles) {
    constexpr int freshPid = 302;
    constexpr int existingPid = 303;
    mockProc->buildProcess(existingPid)
        .withEnviron({{"LANG", "C"}})
        .withIoStats({.readBytes = ioReadBytes, .writeBytes = ioWriteBytes})
        .withMap({.addressRange = "1000-2000", .perms = "rw-p", .pathname = "[heap]"})
        .create();

    const ProcessAnalyzer analyzer(mockRootPath);
    for (const int pid : {freshPid, existingPid}) {
        SCOPED_TRACE(pid);
        mockProc->buildProcess(pid).withEnviron({}).withIoStats({}).withMaps({}).create();

        const auto environment = analyzer.getProcessEnvironment(pid);
        EXPECT_TRUE(environment && environment->empty());
        const auto maps = analyzer.getProcessMemoryMaps(pid);
        EXPECT_TRUE(maps && maps->empty());
        const auto process = analyzer.getProcessDetails(pid);
        ASSERT_TRUE(process.has_value());
        EXPECT_TRUE(process->ioAvailable);
        EXPECT_EQ(process->ioReadBytes, 0);
        EXPECT_EQ(process->ioWriteBytes, 0);
    }
}

TEST_F(ProcessBuilderTest, SocketTableAndDescriptorInAnyOrder) {
    constexpr int tableFirstPid = 302;
    constexpr int descriptorFirstPid = 303;
    const std::string tcpTable =
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000  1000  0 12345\n";

    mockProc->createSocketTable(tableFirstPid, "tcp", tcpTable);
    mockProc->buildProcess(tableFirstPid).withFd(fd10, "socket:[12345]").create();
    mockProc->buildProcess(descriptorFirstPid).withFd(fd10, "socket:[12345]").create();
    mockProc->createSocketTable(descriptorFirstPid, "tcp", tcpTable);

    const ProcessAnalyzer analyzer(mockRootPath);
    for (const int pid : {descriptorFirstPid, tableFirstPid}) {
        SCOPED_TRACE(pid);
        const auto connections = analyzer.getNetworkConnections(pid);
        ASSERT_TRUE(connections.has_value());
        ASSERT_EQ(connections->size(), 1U);
        EXPECT_EQ(connections->front().inode, inode);
    }
}

TEST_F(MockProcTest, InitHasNoParentByDefault) {
    mockProc->buildProcess(1).withName("init").create();
    const auto status = readFileContent(mockRootPath / "1" / "status").value_or("");
    const auto stat = readFileContent(mockRootPath / "1" / "stat").value_or("");
    EXPECT_TRUE(status.contains("\nPPid:\t0\n")) << status;
    EXPECT_TRUE(stat.starts_with("1 (init) R 0 ")) << stat;
}

TEST_F(MockProcTest, AddThread) {
    const int parentPid = 400;
    const int threadId = 401;
    
    mockProc->buildProcess(parentPid).withName("parent").withParent(1).create();
    const auto leaderStatBefore = readFileContent(mockRootPath / std::to_string(parentPid) / "stat");
    ASSERT_TRUE(leaderStatBefore.has_value());
    
    MockProc::AddThreadOptions options;
    options.name = "child_thread";
    options.statData.pid = threadId;
    options.statData.state = 'S';
    
    mockProc->addThread(parentPid, threadId, options);
    
    fs::path threadPath = mockRootPath / std::to_string(threadId);
    fs::path taskPath = mockRootPath / std::to_string(parentPid) / "task" / std::to_string(threadId);
    
    ASSERT_FALSE(fs::exists(threadPath));
    ASSERT_TRUE(fs::exists(taskPath));
    EXPECT_EQ(readFileContent(mockRootPath / std::to_string(parentPid) / "stat"), leaderStatBefore);
    
    auto statContent = readFileContent(taskPath / "stat");
    if (statContent) {
        EXPECT_TRUE(statContent.value().contains("(child_thread)"));
        EXPECT_TRUE(statContent.value().contains(std::to_string(threadId)));
        EXPECT_EQ(statContent.value().back(), '\n');
    } else {
        FAIL() << "Expected to read file content.";
    }
    
    ASSERT_TRUE(fs::is_symlink(taskPath / "exe"));
    fs::path symlinkTarget = fs::read_symlink(taskPath / "exe");
    EXPECT_EQ(symlinkTarget.string(), "../../exe");
}
