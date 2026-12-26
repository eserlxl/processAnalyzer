// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "utils/testing_framework.h"

#include <array>
#include <cerrno>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>
#include <utility>

namespace {

constexpr int parentPid = 100;
constexpr int workerPid = 200;
constexpr int absentPid = 999;

class StopOnSecondMarkerBuf : public std::streambuf {
public:
    explicit StopOnSecondMarkerBuf(std::string markerText) : marker(std::move(markerText)) {}

    [[nodiscard]] const std::string& str() const { return buffer; }

protected:
    int_type overflow(int_type ch) override {
        if (failed) {
            return traits_type::eof();
        }
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
            return traits_type::not_eof(ch);
        }
        buffer.push_back(traits_type::to_char_type(ch));
        if (countMarkers() >= 2) {
            failed = true;
            return traits_type::eof();
        }
        return ch;
    }

    std::streamsize xsputn(const char* s, std::streamsize count) override {
        std::streamsize written = 0;
        for (std::streamsize i = 0; i < count; ++i) {
            if (traits_type::eq_int_type(overflow(traits_type::to_int_type(s[i])), traits_type::eof())) {
                break;
            }
            ++written;
        }
        return written;
    }

private:
    [[nodiscard]] int countMarkers() const {
        int count = 0;
        std::size_t pos = 0;
        while ((pos = buffer.find(marker, pos)) != std::string::npos) {
            ++count;
            pos += marker.size();
        }
        return count;
    }

    std::string marker;
    std::string buffer;
    bool failed = false;
};

class ScopedCoutBuf {
public:
    explicit ScopedCoutBuf(std::streambuf* buf) : previous(std::cout.rdbuf(buf)) {}

    ~ScopedCoutBuf() { std::cout.rdbuf(previous); }

    ScopedCoutBuf(const ScopedCoutBuf&) = delete;
    ScopedCoutBuf& operator=(const ScopedCoutBuf&) = delete;
    ScopedCoutBuf(ScopedCoutBuf&&) = delete;
    ScopedCoutBuf& operator=(ScopedCoutBuf&&) = delete;

private:
    std::streambuf* previous;
};

class StdoutFdCapture {
public:
    StdoutFdCapture() { testing::internal::CaptureStdout(); }
    ~StdoutFdCapture() { (void)testing::internal::GetCapturedStdout(); }

    StdoutFdCapture(const StdoutFdCapture&) = delete;
    StdoutFdCapture& operator=(const StdoutFdCapture&) = delete;
    StdoutFdCapture(StdoutFdCapture&&) = delete;
    StdoutFdCapture& operator=(StdoutFdCapture&&) = delete;
};

class CliCommandsTest : public testing::Test {
protected:
    MockProc mockProc{"cli_commands"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
    ParsedArguments args;
    std::ostringstream out;
    std::ostringstream err;

    void SetUp() override {
        mockProc.buildProcess(parentPid).withName("parent")
            .withStatusField("VmRSS", "120 kB").withStatusField("VmSize", "1200 kB").create();
        mockProc.buildProcess(workerPid).withName("worker").withParent(parentPid)
            .withStatusField("VmRSS", "300 kB").withStatusField("VmSize", "3000 kB").create();

        args.command = "list";
        args.selectedColumns = {"pid", "name"};
        outputFormat.copyfmt(std::cout);
        originalOut = std::cout.rdbuf(out.rdbuf());
        originalErr = std::cerr.rdbuf(err.rdbuf());
    }

    void TearDown() override {
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        std::cout.copyfmt(outputFormat);
    }

    void populateSystemTree(bool includeMeminfo = true) {
        constexpr double uptimeSeconds = 3661.0;
        constexpr double idleSeconds = 1200.0;
        constexpr unsigned long memTotalKb = 1048576;
        constexpr unsigned long memFreeKb = 524288;
        constexpr unsigned long memAvailableKb = 786432;
        constexpr unsigned long buffersKb = 32768;
        constexpr unsigned long cachedKb = 65536;
        constexpr unsigned long long rxBytes = 1024;
        constexpr unsigned long long rxPackets = 10;
        constexpr unsigned long long txBytes = 2048;
        constexpr unsigned long long txPackets = 20;

        mockProc.createUptime(uptimeSeconds, idleSeconds);
        mockProc.createVersion("Linux version 6.0.0-test");
        mockProc.createFileAt("sys/kernel/hostname", "test-host\n");
        mockProc.createFileAt("loadavg", "17.42 0.04 1.25 1/2 200\n");
        const MockProc::SystemStatData cpuStat{
            .user = 100,
            .nice = 0,
            .system = 50,
            .idle = 850,
            .ctxt = 5000,
            .btime = 1700000000,
            .processes = 42,
        };
        mockProc.createSystemStat({cpuStat, cpuStat});
        if (includeMeminfo) {
            const MockProc::MeminfoData meminfo{
                .memTotalKb = memTotalKb,
                .memFreeKb = memFreeKb,
                .memAvailableKb = memAvailableKb,
                .buffersKb = buffersKb,
                .cachedKb = cachedKb,
                .swapTotalKb = 0,
                .swapFreeKb = 0,
            };
            mockProc.createMeminfo(meminfo);
        }
        mockProc.createFileAt("mounts", "");
        const MockProc::NetDevStats netDev{
            .interface = "eth0",
            .rx_bytes = rxBytes,
            .rx_packets = rxPackets,
            .tx_bytes = txBytes,
            .tx_packets = txPackets,
        };
        mockProc.createNetDev({netDev});
        mockProc.createFileAt("diskstats", "   8       0 sda 10 0 20 1 30 0 40 2 0 3 3\n");
    }

    void expectSuccess() {
        EXPECT_EQ(runCommand(args, analyzer), 0);
        EXPECT_TRUE(err.str().empty()) << err.str();
    }

private:
    std::ios outputFormat{nullptr};
    std::streambuf* originalOut = nullptr;
    std::streambuf* originalErr = nullptr;
};

TEST_F(CliCommandsTest, ListTable) {
    expectSuccess();

    const std::string output = out.str();
    EXPECT_TRUE(output.starts_with("PID"));
    EXPECT_NE(output.find("NAME"), std::string::npos);
    EXPECT_NE(output.find("parent"), std::string::npos);
    EXPECT_NE(output.find("worker"), std::string::npos);
}

TEST_F(CliCommandsTest, ListCsv) {
    args.outputFormat = "csv";

    expectSuccess();

    EXPECT_EQ(out.str(), "pid,name\n100,parent\n200,worker\n");
}

TEST_F(CliCommandsTest, ListJson) {
    args.outputFormat = "json";

    expectSuccess();

    EXPECT_EQ(out.str(),
              "[\n  {\n    \"pid\": 100,\n    \"name\": \"parent\"\n  },\n"
              "  {\n    \"pid\": 200,\n    \"name\": \"worker\"\n  }\n]\n");
}

TEST_F(CliCommandsTest, ListNdjson) {
    args.outputFormat = "ndjson";

    expectSuccess();

    EXPECT_EQ(out.str(), "{\"pid\": 100, \"name\": \"parent\"}\n{\"pid\": 200, \"name\": \"worker\"}\n");
}

TEST_F(CliCommandsTest, ListField) {
    args.singleField = "pid";

    expectSuccess();

    EXPECT_EQ(out.str(), "100\n200\n");
}

TEST_F(CliCommandsTest, ListFieldWithNoMatches) {
    args.singleField = "pid";
    args.name = "absent";

    expectSuccess();

    EXPECT_TRUE(out.str().empty());
}

TEST_F(CliCommandsTest, ListReportsOutputFlushFailure) {
    class FullOutputBuffer : public std::stringbuf {
        int sync() override {
            errno = ENOSPC;
            return -1;
        }
    } buffer;

    args.outputFormat = "json";
    auto* original = std::cout.rdbuf(&buffer);
    const int result = runCommand(args, analyzer);
    std::cout.rdbuf(original);

    EXPECT_EQ(result, 1);
    EXPECT_EQ(err.str(), "Error: cannot write the output: " + std::generic_category().message(ENOSPC) + '\n');
}

class MachineOutputTest : public CliCommandsTest {};

TEST_F(MachineOutputTest, ListWithNoMatchesUsesSelectedFormat) {
    constexpr std::string_view noMatches = "No processes found matching criteria.\n";
    struct FormatCase {
        const char* format;
        std::string_view expected;
    };
    constexpr std::array formats{
        FormatCase{.format = "json", .expected = "[]\n"},
        FormatCase{.format = "csv", .expected = "pid,name\n"},
        FormatCase{.format = "ndjson", .expected = ""},
        FormatCase{.format = "table", .expected = noMatches},
        FormatCase{.format = "vertical", .expected = noMatches},
        FormatCase{.format = "tree", .expected = noMatches},
    };

    args.name = "absent";
    for (const auto& [format, expected] : formats) {
        SCOPED_TRACE(format);
        args.outputFormat = format;
        expectSuccess();
        EXPECT_EQ(out.str(), expected);
        out.str("");
    }

    args.outputFormat.reset();
    args.singleField = "pid";
    expectSuccess();
    EXPECT_TRUE(out.str().empty());
}

TEST_F(MachineOutputTest, JsonAndNdjsonRepairProcessNames) {
    struct NameCase {
        const char* description;
        const char* name;
        const char* expected;
    };
    constexpr const char* validUtf8 = "\xC2\x80\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF"
                                      "\xF0\x90\x80\x80\xF4\x8F\xBF\xBF";
    constexpr std::array names{
        NameCase{.description = "valid UTF-8 boundaries", .name = validUtf8, .expected = validUtf8},
        NameCase{.description = "invalid leading byte", .name = "a\xFFz", .expected = "a\uFFFDz"},
        NameCase{.description = "stray continuation", .name = "\x80", .expected = "\uFFFD"},
        NameCase{.description = "truncated sequence", .name = "\xE2\x82", .expected = "\uFFFD\uFFFD"},
        NameCase{
            .description = "missing continuation before ASCII and valid UTF-8",
            .name = "\xE2\x82!\xC2\xA2",
            .expected = "\uFFFD\uFFFD!\xC2\xA2",
        },
        NameCase{.description = "overlong two-byte form", .name = "\xC0\xAF", .expected = "\uFFFD\uFFFD"},
        NameCase{.description = "overlong three-byte form", .name = "\xE0\x9F\xBF", .expected = "\uFFFD\uFFFD\uFFFD"},
        NameCase{
            .description = "overlong four-byte form",
            .name = "\xF0\x8F\xBF\xBF",
            .expected = "\uFFFD\uFFFD\uFFFD\uFFFD",
        },
        NameCase{.description = "surrogate", .name = "\xED\xA0\x80", .expected = "\uFFFD\uFFFD\uFFFD"},
        NameCase{
            .description = "above U+10FFFF",
            .name = "\xF4\x90\x80\x80",
            .expected = "\uFFFD\uFFFD\uFFFD\uFFFD",
        },
        NameCase{
            .description = "out-of-range leading byte",
            .name = "\xF5\x80\x80\x80",
            .expected = "\uFFFD\uFFFD\uFFFD\uFFFD",
        },
    };
    for (const auto& [description, name, expected] : names) {
        SCOPED_TRACE(description);
        ProcessInfo process;
        process.name = name;
        printProcessJson({process}, {"name"});
        printProcessNdjson({process}, {"name"});
        EXPECT_EQ(out.str(), std::string{"[\n  {\n    \"name\": \""} + expected + "\"\n  }\n]\n" +
                             "{\"name\": \"" + expected + "\"}\n");
        out.str("");
    }
}

TEST_F(MachineOutputTest, CsvQuotesAnEmptySingleColumnRow) {
    constexpr int emptyCmdlinePid = 300;
    mockProc.buildProcess(emptyCmdlinePid).withCmdline({}).create();
    args.pid = emptyCmdlinePid;
    args.outputFormat = "csv";
    args.selectedColumns = {"cmdline"};

    expectSuccess();

    EXPECT_EQ(out.str(), "cmdline\n\"\"\n");
}

TEST_F(CliCommandsTest, ListFiltersByPid) {
    args.pid = workerPid;
    args.outputFormat = "json";

    expectSuccess();

    EXPECT_EQ(out.str(), "[\n  {\n    \"pid\": 200,\n    \"name\": \"worker\"\n  }\n]\n");
}

TEST_F(CliCommandsTest, ListDistinguishesTracingStopFromStop) {
    MockProc::ProcStatData stat;
    stat.pid = parentPid;
    stat.comm = "parent";
    stat.state = 'T';
    mockProc.createStat(parentPid, stat);
    stat.pid = workerPid;
    stat.comm = "worker";
    stat.state = 't';
    mockProc.createStat(workerPid, stat);

    std::string program = "processAnalyzer";
    std::string command = "list";
    std::string filter = "--state";
    std::string state = "t";
    const std::array argv{program.data(), command.data(), filter.data(), state.data()};
    const auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed);
    args = *parsed;
    args.singleField = "pid";
    expectSuccess();

    EXPECT_EQ(out.str(), "200\n");
}

TEST_F(CliCommandsTest, ListFieldWithAbsentPidIsEmpty) {
    args.pid = absentPid;
    args.singleField = "pid";

    expectSuccess();

    EXPECT_TRUE(out.str().empty());
}

TEST_F(CliCommandsTest, ListTree) {
    args.outputFormat = "tree";

    expectSuccess();

    EXPECT_EQ(out.str(), "100 parent\n  200 worker\n");
}

TEST_F(CliCommandsTest, ListVertical) {
    args.outputFormat = "vertical";

    expectSuccess();

    const std::string output = out.str();
    EXPECT_TRUE(output.starts_with("PID:"));
    EXPECT_NE(output.find("\n\nPID:"), std::string::npos);
    EXPECT_NE(output.find("parent\n"), std::string::npos);
    EXPECT_NE(output.find("worker\n"), std::string::npos);
}

TEST_F(CliCommandsTest, NameFiltersList) {
    args.command = "name";
    args.name = "worker";
    args.singleField = "pid";

    expectSuccess();

    EXPECT_EQ(out.str(), "200\n");
}

TEST_F(CliCommandsTest, UserListsProcesses) {
    args.command = "user";
    args.user = "Unknown";
    args.singleField = "pid";

    expectSuccess();

    EXPECT_EQ(out.str(), "100\n200\n");
}

TEST_F(CliCommandsTest, PidUsesSelectedOutput) {
    args.command = "pid";
    args.pid = workerPid;
    args.outputFormat = "csv";

    expectSuccess();

    EXPECT_EQ(out.str(), "pid,name\n200,worker\n");
}

TEST_F(CliCommandsTest, ShowPrintsDetailsAndChildren) {
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showChildren = true;

    expectSuccess();

    const std::string output = out.str();
    EXPECT_TRUE(output.starts_with("PID:"));
    EXPECT_NE(output.find("parent\n"), std::string::npos);
    const auto children = output.find("\nChildren:\n");
    ASSERT_NE(children, std::string::npos);
    EXPECT_NE(output.find("worker", children), std::string::npos);
}

TEST_F(CliCommandsTest, ShowMissingPidReportsError) {
    args.command = "show";
    args.pid = absentPid;

    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_TRUE(out.str().empty());
    EXPECT_EQ(err.str(), "Error: Analyzer: Process not found\n");
}

TEST_F(CliCommandsTest, ShowOpenFilesAndNetworkBothReportLockedFdError) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    const auto fdDir = std::filesystem::path(std::to_string(parentPid)) / "fd";
    mockProc.createDirectoryAt(fdDir);
    std::filesystem::permissions(std::filesystem::path(mockProc.getPath()) / fdDir,
                                 std::filesystem::perms::none);
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showOpenFiles = true;
    args.showNetworkConnections = true;

    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_NE(err.str().find("Error reading open files:"), std::string::npos);
    EXPECT_NE(err.str().find("Error reading network connections:"), std::string::npos);
    EXPECT_EQ(out.str().find("No open files found."), std::string::npos);
    EXPECT_EQ(out.str().find("No network connections found."), std::string::npos);
}

TEST_F(CliCommandsTest, ShowEmptyReadableFdFolderReportsEmptyLists) {
    mockProc.createDirectoryAt(std::filesystem::path(std::to_string(parentPid)) / "fd");
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showOpenFiles = true;
    args.showNetworkConnections = true;

    expectSuccess();
    EXPECT_NE(out.str().find("No open files found."), std::string::npos);
    EXPECT_NE(out.str().find("No network connections found."), std::string::npos);
}

TEST_F(CliCommandsTest, SummaryJson) {
    args.command = "summary";
    args.outputFormat = "json";

    expectSuccess();

    EXPECT_EQ(out.str(), "{\"process_count\": 2, \"by_state\": {\"R\": 2}, \"zombie_count\": 0, "
                         "\"total_threads\": 2, \"total_resident_kb\": 420, \"total_virtual_kb\": 4200}\n");
}

TEST_F(CliCommandsTest, SystemJson) {
    mockProc.createFileAt("loadavg", "0.25 0.5 1.5 1/2 200\n");
    args.command = "system";
    args.outputFormat = "json";

    EXPECT_EQ(runCommand(args, analyzer), 0);

    EXPECT_EQ(out.str(), "{\n  \"load_average\": {\"one\": 0.25, \"five\": 0.5, \"fifteen\": 1.5}\n}\n");
    EXPECT_NE(err.str().find("Error reading memory:"), std::string::npos);
}

TEST_F(CliCommandsTest, FailedSystemSectionIsNamed) {
    populateSystemTree(/*includeMeminfo=*/false);
    args.command = "system";

    EXPECT_EQ(runCommand(args, analyzer), 0);
    EXPECT_NE(out.str().find("=== Load Average ==="), std::string::npos);
    EXPECT_EQ(out.str().find("=== Memory"), std::string::npos);
    EXPECT_TRUE(err.str().starts_with("Error reading memory: ")) << err.str();
    EXPECT_EQ(err.str().find('\n'), err.str().size() - 1) << err.str();

    out.str("");
    out.clear();
    err.str("");
    err.clear();
    args.outputFormat = "json";

    EXPECT_EQ(runCommand(args, analyzer), 0);
    EXPECT_NE(out.str().find("\"load_average\""), std::string::npos);
    EXPECT_EQ(out.str().find("\"memory_kb\""), std::string::npos);
    EXPECT_TRUE(err.str().starts_with("Error reading memory: ")) << err.str();
    EXPECT_EQ(err.str().find('\n'), err.str().size() - 1) << err.str();

    MockProc emptyProc{"empty_system"};
    ProcessAnalyzer emptyAnalyzer{emptyProc.getPath()};

    out.str("");
    out.clear();
    err.str("");
    err.clear();
    args.outputFormat.reset();
    EXPECT_EQ(runCommand(args, emptyAnalyzer), 1);
    EXPECT_TRUE(out.str().empty());
    EXPECT_NE(err.str().find("Error reading memory: "), std::string::npos);
    EXPECT_NE(err.str().find("Error reading load average: "), std::string::npos);

    out.str("");
    out.clear();
    err.str("");
    err.clear();
    args.outputFormat = "json";
    EXPECT_EQ(runCommand(args, emptyAnalyzer), 1);
    EXPECT_TRUE(out.str().empty());
    EXPECT_NE(err.str().find("Error reading memory: "), std::string::npos);
    EXPECT_NE(err.str().find("Error reading load average: "), std::string::npos);
}

TEST_F(CliCommandsTest, WatchFramesAreEqual) {
    populateSystemTree();
    args.command = "system";

    expectSuccess();
    const std::string firstFrame = out.str();
    EXPECT_NE(firstFrame.find("17.42\n"), std::string::npos) << firstFrame;
    EXPECT_NE(firstFrame.find("0.04\n"), std::string::npos) << firstFrame;

    out.str("");
    out.clear();
    err.str("");
    err.clear();

    expectSuccess();
    EXPECT_EQ(out.str(), firstFrame);

    const auto savedFlags = std::cout.flags();
    const auto savedPrecision = std::cout.precision();
    out.str("");
    out.clear();
    err.str("");
    err.clear();
    args.command = "top";
    expectSuccess();
    EXPECT_EQ(std::cout.flags(), savedFlags);
    EXPECT_EQ(std::cout.precision(), savedPrecision);
}

TEST_F(CliCommandsTest, NoScreenCodesInFiles) {
    populateSystemTree();
    const StdoutFdCapture captureFd;

    args.command = "system";
    args.watchIntervalSeconds = 0;
    {
        StopOnSecondMarkerBuf systemBuf("=== System Information ===\n");
        const ScopedCoutBuf redirect(&systemBuf);
        EXPECT_EQ(runCommand(args, analyzer), 1);
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
        EXPECT_EQ(systemBuf.str().find('\033'), std::string::npos) << systemBuf.str();
        EXPECT_TRUE(systemBuf.str().starts_with("=== System Information ===\n")) << systemBuf.str();
        EXPECT_NE(systemBuf.str().find("\n\n=== System Information ===\n"), std::string::npos)
            << systemBuf.str();
    }

    err.str("");
    err.clear();
    args.command = "top";
    args.topByMem = true;
    args.watchIntervalSeconds = 0;
    {
        StopOnSecondMarkerBuf topBuf("=== Top processes by resident memory ===\n");
        const ScopedCoutBuf redirect(&topBuf);
        EXPECT_EQ(runCommand(args, analyzer), 1);
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
        EXPECT_EQ(topBuf.str().find('\033'), std::string::npos) << topBuf.str();
        EXPECT_TRUE(topBuf.str().starts_with("=== Top processes by resident memory ===\n"))
            << topBuf.str();
        EXPECT_NE(topBuf.str().find("\n\n=== Top processes by resident memory ===\n"),
                  std::string::npos)
            << topBuf.str();
    }
}

TEST_F(MachineOutputTest, SystemJsonRepairsNetworkInterfaceNames) {
    mockProc.createFileAt("net/dev", "header\nheader\neth\xFF: 1 2 0 0 0 0 0 0 3 4 0 0\n");
    args.command = "system";
    args.outputFormat = "json";

    EXPECT_EQ(runCommand(args, analyzer), 0);

    EXPECT_NE(out.str().find("\"interface\": \"eth\uFFFD\""), std::string::npos);
    EXPECT_EQ(out.str().find('\xFF'), std::string::npos);
}

TEST_F(CliCommandsTest, TopByMemoryRanksAndLimitsResults) {
    args.command = "top";
    args.outputFormat = "json";
    args.topByMem = true;
    args.topCount = 1;

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 200, \"resident_kb\": 300, \"name\": \"worker\"}]\n");
}

TEST_F(CliCommandsTest, TopByMemoryFiltersByPid) {
    args.command = "top";
    args.outputFormat = "json";
    args.topByMem = true;
    args.topCount = 1;
    args.pid = parentPid;

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 100, \"resident_kb\": 120, \"name\": \"parent\"}]\n");
}

TEST_F(MachineOutputTest, TopJsonRepairsProcessNames) {
    constexpr int oddNamePid = 300;
    mockProc.buildProcess(oddNamePid).withName("odd\xFF").withStatusField("VmRSS", "400 kB").create();
    args.command = "top";
    args.outputFormat = "json";
    args.topByMem = true;
    args.topCount = 1;

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 300, \"resident_kb\": 400, \"name\": \"odd\uFFFD\"}]\n");
}

TEST_F(CliCommandsTest, UnknownCommandReportsErrorAndUsage) {
    args.command = "unknown";

    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_EQ(err.str(), "Error: Unknown command 'unknown'.\n");
    EXPECT_TRUE(out.str().starts_with("Usage: processAnalyzer"));
}

TEST_F(CliCommandsTest, SignalZeroReportsSuccessfulProbe) {
    const auto child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        ::_exit(0);
    }

    const auto pid = std::to_string(child);
    mockProc.createDirectoryAt(pid);
    args.command = "signal";
    args.pid = child;
    args.signalNumber = 0;
    expectSuccess();

    pid_t waited = 0;
    do {
        waited = ::waitpid(child, nullptr, 0);
    } while (waited < 0 && errno == EINTR);
    EXPECT_EQ(waited, child);
    EXPECT_EQ(out.str(), "Process " + pid + " exists and can be signaled.\n");
}

} // namespace
