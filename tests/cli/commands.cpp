// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "cli/summary.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <numeric>
#include <optional>
#include <regex>
#include <sched.h>
#include <sstream>
#include <streambuf>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/inotify.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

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
        mockProc.createFileAt("etc/os-release", "NAME=Test\n");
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

using RegexFilterTest = CliCommandsTest;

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

using HelpOutputTest = CliCommandsTest;

TEST_F(HelpOutputTest, ReportsWriteFailure) {
    args.showHelp = true;
    StopOnSecondMarkerBuf buffer("\n");
    const ScopedCoutBuf redirect(&buffer);

    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_TRUE(buffer.str().starts_with("Usage: processAnalyzer"));
    EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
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
        NameCase{.description = "two leading bytes", .name = "\xC3\xC3", .expected = "\uFFFD\uFFFD"},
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

TEST_F(CliCommandsTest, NoTruncateCmdlineKeepsOnlyTheCommandLineWhole) {
    constexpr std::size_t length = 60;
    const std::string arguments(length, 'x');
    mockProc.buildProcess(workerPid).withName(std::string(length, 'n')).withCmdline({arguments}).create();
    args.pid = workerPid;
    args.selectedColumns = {"name", "cmdline"};
    const std::string shortName = std::string(24, 'n') + "~ ";

    expectSuccess();
    EXPECT_TRUE(out.str().ends_with('\n' + shortName + std::string(39, 'x') + "~\n")) << out.str();

    args.noTruncateCmdline = true;
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with('\n' + shortName + arguments + '\n')) << out.str();
}

auto parseCommand(std::vector<std::string> words) {
    std::vector<char*> argv(words.size());
    std::ranges::transform(words, argv.begin(), [](std::string& word) { return word.data(); });
    return parseCommandLine(static_cast<int>(argv.size()), argv);
}

std::string commandOutput(const fs::path& procPath, const ParsedArguments& args) {
    ProcessAnalyzer analyzer(procPath);
    std::ostringstream out;
    const ScopedCoutBuf redirect(out.rdbuf());
    EXPECT_EQ(runCommand(args, analyzer), 0);
    return out.str();
}

class CommandLineFilterTest : public MockProcTest {
protected:
    void expectPid(const char* option, const char* value, int expectedPid) {
        SCOPED_TRACE(option);
        const auto args = parseCommand({"processAnalyzer", "list", option, value, "--field", "pid"});
        ASSERT_TRUE(args);
        EXPECT_EQ(commandOutput(mockRootPath, *args), std::to_string(expectedPid) + "\n");
    }
};

TEST_F(CommandLineFilterTest, EachConnectionFilterSelectsItsProcess) {
    mockProc->buildProcess(parentPid).withName("server").withFd(3, "socket:[10001]").create();
    mockProc->buildProcess(workerPid).withName("client").withFd(3, "socket:[10002]").create();
    mockProc->createSocketTable(parentPid, "tcp",
        "header\n"
        "0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    // 10.0.0.10 reads the same in both byte orders.
    mockProc->createSocketTable(workerPid, "udp",
        "header\n"
        "0: 0100007F:C000 0A00000A:0035 01 00000000:00000000 00:00000000 00000000 1000 0 10002\n");

    expectPid("--network", "8080", parentPid);
    expectPid("--remote-port", "53", workerPid);
    expectPid("--remote-addr", "10.0.0", workerPid);
    expectPid("--remote-addr-regex", R"(^10\.)", workerPid);
    expectPid("--net-protocol", "udp", workerPid);
    expectPid("--net-state", "listen", parentPid);
}

TEST_F(CommandLineFilterTest, EachStaticFilterSelectsItsProcess) {
    mockProc->buildProcess(parentPid).withName("parent").withStat({.comm = "parent", .state = 'S'})
        .withExe("/opt/bin/manager").withStatusField("Uid", "3999999999\t3999999999\t3999999999\t3999999999")
        .withStatusField("VmRSS", "120 kB").withStatusField("VmSize", "3000 kB").create();
    mockProc->buildProcess(workerPid).withName("worker").withParent(parentPid)
        .withStat({.comm = "worker", .priority = 4})
        .withCmdline({"worker", "--batch"}).withStatusField("Uid", "42\t42\t42\t42")
        .withStatusField("VmRSS", "300 kB").withStatusField("VmSize", "1200 kB")
        .withStatusField("Threads", "4").create();

    struct FilterCase {
        const char* option;
        const char* value;
        int pid;
    };
    constexpr auto cases = std::to_array<FilterCase>({
        {.option = "--uid", .value = "42", .pid = workerPid},
        {.option = "--ppid", .value = "100", .pid = workerPid},
        {.option = "--state", .value = "S", .pid = parentPid},
        {.option = "--user", .value = "3999999999", .pid = parentPid},
        {.option = "--cmdline", .value = "batch", .pid = workerPid},
        {.option = "--exec-path", .value = "manager", .pid = parentPid},
        {.option = "--min-rss", .value = "300", .pid = workerPid},
        {.option = "--max-rss", .value = "120", .pid = parentPid},
        {.option = "--min-vm", .value = "3000", .pid = parentPid},
        {.option = "--max-vm", .value = "1200", .pid = workerPid},
        {.option = "--min-threads", .value = "4", .pid = workerPid},
        {.option = "--max-threads", .value = "1", .pid = parentPid},
        {.option = "--min-priority", .value = "20", .pid = parentPid},
        {.option = "--max-priority", .value = "4", .pid = workerPid},
        {.option = "--name-regex", .value = "^work", .pid = workerPid},
        {.option = "--cmdline-regex", .value = "batch$", .pid = workerPid},
        {.option = "--exec-path-regex", .value = "manager$", .pid = parentPid},
    });
    for (const auto& [option, value, pid] : cases) {
        expectPid(option, value, pid);
    }
}

TEST_F(CommandLineFilterTest, SummaryCountsTheSelectedProcesses) {
    mockProc->buildProcess(parentPid).withName("parent").withStatusField("Threads", "2").create();
    mockProc->buildProcess(workerPid).withName("worker").withStatusField("Threads", "4").create();

    const auto args = parseCommand({"processAnalyzer", "summary", "--name", "work", "-o", "json"});
    ASSERT_TRUE(args);
    const auto output = commandOutput(mockRootPath, *args);
    EXPECT_TRUE(output.starts_with("{\"process_count\": 1, ")) << output;
    EXPECT_TRUE(output.contains("\"total_threads\": 4,")) << output;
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

    const auto parsed = parseCommand({"processAnalyzer", "list", "--state", "t"});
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
    EXPECT_FALSE(output.ends_with("\n\n"));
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

TEST_F(CliCommandsTest, NameFiltersIgnoreAsciiCase) {
    constexpr int nginxPid = 300;
    mockProc.buildProcess(nginxPid).withName("NGINX").withStatusField("VmRSS", "400 kB").create();
    args.name = "nginx";
    args.singleField = "pid";

    for (const auto* command : {"list", "name"}) {
        SCOPED_TRACE(command);
        args.command = command;
        out.str({});
        expectSuccess();
        EXPECT_EQ(out.str(), "300\n");
    }

    args.command = "top";
    args.singleField.reset();
    args.outputFormat = "json";
    args.topByMem = true;
    out.str({});
    expectSuccess();
    EXPECT_EQ(out.str(), "[{\"pid\": 300, \"resident_kb\": 400, \"name\": \"NGINX\"}]\n");
}

TEST_F(RegexFilterTest, PreservesSearchMatches) {
    constexpr std::array cases{
        std::pair{"^worker", true},
        std::pair{"^--flag", false},
        std::pair{"abab$", true},
        std::pair{"worker$", false},
        std::pair{"^missing|--flag", true},
        std::pair{"^missing|absent$", false},
        std::pair{"WORKER", false},
        std::pair{"", true},
        std::pair{R"((ab)\1$)", true},
        std::pair{R"((ab)\1c)", false},
    };
    mockProc.createCmdline(workerPid, {"worker\n--flag abab"});
    args.pid = workerPid;
    args.singleField = "pid";

    for (const auto& [pattern, matches] : cases) {
        SCOPED_TRACE(pattern);
        args.cmdlineRegexPattern = pattern;
        out.str({});
        expectSuccess();
        EXPECT_EQ(out.str(), matches ? "200\n" : "");
    }
}

TEST_F(RegexFilterTest, RejectsPatternThatOnlyCompilesWithWrapper) {
    std::string program = "processAnalyzer";
    std::string command = "list";
    std::string option = "--cmdline-regex";
    std::string pattern = "a)(b";
    std::array argv{program.data(), command.data(), option.data(), pattern.data()};
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
    EXPECT_EQ(err.str(), "Error: invalid regex for --cmdline-regex 'a)(b'.\n");
}

TEST_F(RegexFilterTest, LongTextWithoutMatchEnds) {
    constexpr std::size_t textLength = 100'000;
    // A backtracking matcher would need minutes for the first pattern and never end on the second.
    constexpr rlimit cpuSeconds{.rlim_cur = 10, .rlim_max = 10};
    args.pid = workerPid;
    args.singleField = "pid";

    for (const auto& [pattern, fill] : {
             std::pair{"x.*y", 'x'},
             std::pair{"(a+)+$", 'a'},
             std::pair{R"(\S+(?=\.war ))", 'x'},
             std::pair{R"([^/]+(?=\.war ))", 'x'},
         }) {
        SCOPED_TRACE(pattern);
        mockProc.createCmdline(workerPid, {std::string(textLength, fill) + '!'});
        args.cmdlineRegexPattern = pattern;
        EXPECT_EXIT({
            ::setrlimit(RLIMIT_CPU, &cpuSeconds);
            ::_exit(runCommand(args, analyzer) == 0 && out.str().empty() ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
}

TEST_F(CliCommandsTest, UserListsProcesses) {
    mockProc.buildProcess(1).withName("init").withStatusField("Uid", "0 0 0 0").create();
    mockProc.createStatus(parentPid, {{"Uid", "100 100 100 100"}});
    mockProc.createStatus(workerPid, {{"Uid", "100 100 100 100"}});
    args.command = "user";
    args.user = "100"; // the test program knows no name for this owner
    args.singleField = "pid";

    expectSuccess();

    EXPECT_EQ(out.str(), "100\n200\n");
}

TEST_F(CliCommandsTest, PidUsesSelectedOutput) {
    args.command = "pid";
    args.pid = workerPid;
    const auto output = [&] {
        out.str("");
        expectSuccess();
        return out.str();
    };
    // Each of these options replaces the detailed report on its own.
    EXPECT_TRUE(output().starts_with("PID      NAME  ")) << out.str();
    args.selectedColumns.clear();
    args.singleField = "name";
    EXPECT_EQ(output(), "worker\n");
    args.singleField.reset();
    args.outputFormat = "csv";
    EXPECT_EQ(output(), "pid,user,name,state,rss\n200,Unknown,worker,R,300\n");
}

TEST_F(CliCommandsTest, OnlyListWithoutBriefPrintsAllDefaultColumns) {
    args.selectedColumns.clear();
    args.outputFormat = "csv";
    const auto header = [&] {
        out.str("");
        expectSuccess();
        return out.str().substr(0, out.str().find('\n'));
    };
    EXPECT_EQ(header(), "pid,user,name,state,rss,vm,threads,cmdline");
    args.briefMode = true;
    EXPECT_EQ(header(), "pid,user,name,state,rss");
    args.briefMode = false;
    args.pid = workerPid;
    for (const char* command : {"name", "user", "show"}) {
        args.command = command;
        EXPECT_EQ(header(), "pid,user,name,state,rss") << command;
    }
    args.command = "list";
    for (const char* format : {"table", "json", "ndjson"}) {
        args.outputFormat = format;
        header();
        EXPECT_TRUE(out.str().contains(args.outputFormat == "table" ? "CMDLINE" : "\"cmdline\": ")) << out.str();
    }
}

TEST_F(CliCommandsTest, ShowListsTheAllowedCpus) {
    mockProc.buildProcess(workerPid).withStatusField("Cpus_allowed_list", "0-2,5").create();
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showAffinity = true;

    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("\n\nCPU Affinity:\n  0, 1, 2, 5\n")) << out.str();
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

TEST_F(CliCommandsTest, ResourceLimitsFitIn80Columns) {
    mockProc.createProcFile(parentPid, "limits",
        "Limit                     Soft Limit           Hard Limit           Units\n"
        "Max processes             18446744073709551615 18446744073709551615 processes\n");
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showLimits = true;

    expectSuccess();

    const std::string output = out.str();
    const auto section = output.find("Resource Limits:\n");
    ASSERT_NE(section, std::string::npos) << output;
    ASSERT_NE(output.find(" processes\n", section), std::string::npos) << output;
    constexpr std::size_t terminalWidth = 80;
    std::istringstream lines{output.substr(section)};
    for (std::string line; std::getline(lines, line);) {
        EXPECT_LE(line.size(), terminalWidth) << line;
    }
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

TEST_F(CliCommandsTest, EmptySectionsSaySo) {
    mockProc.createDirectoryAt(fs::path(std::to_string(workerPid)) / "fd");
    for (const char* file : {"environ", "maps", "limits", "cgroup"}) {
        mockProc.createProcFile(workerPid, file, "");
    }
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showChildren = args.showDescendants = args.showOpenFiles = args.showNetworkConnections = true;
    args.showEnv = args.showMemoryMaps = args.showLimits = args.showCgroupInfo = true;

    expectSuccess();
    EXPECT_TRUE(out.str().ends_with(
        "\n\nNo children found.\n\nNo descendants found.\n\nNo open files found.\n\nNo network connections found.\n"
        "\nNo environment variables found.\n\nNo memory maps found.\n"
        "\nNo resource limits found.\n\nNo cgroup entries found.\n")) << out.str();
}

TEST_F(CliCommandsTest, SectionsWithVerticalOutput) {
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showChildren = true;
    expectSuccess();
    const auto byDefault = out.str();
    EXPECT_TRUE(byDefault.contains("\nChildren:\n")) << byDefault;

    out.str("");
    args.outputFormat = "vertical";
    expectSuccess();
    EXPECT_EQ(out.str(), byDefault);
}

TEST_F(CliCommandsTest, UnreadableProcFolderExitsOne) {
    analyzer.setProcPath(analyzer.getProcPath() / "absent");
    for (const auto& words : std::to_array<std::vector<std::string>>({
             {"processAnalyzer", "list"}, {"processAnalyzer", "summary"}, {"processAnalyzer", "top"},
             {"processAnalyzer", "top", "--mem"}, {"processAnalyzer", "top", "--name", "worker"},
         })) {
        SCOPED_TRACE(testing::PrintToString(words));
        err.str("");
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(runCommand(*parsed, analyzer), 1);
        EXPECT_TRUE(err.str().starts_with("Error ")) << err.str();
        EXPECT_EQ(out.str(), "");
    }
}

TEST_F(CliCommandsTest, FailedSectionExitsOne) {
    // The mock process has none of the files that these sections read.
    const auto sections = std::to_array<std::pair<bool ParsedArguments::*, std::string_view>>({
        {&ParsedArguments::showOpenFiles, "Error reading open files: "},
        {&ParsedArguments::showNetworkConnections, "Error reading network connections: "},
        {&ParsedArguments::showThreads, "Error reading threads: "},
        {&ParsedArguments::showEnv, "Error reading environment: "},
        {&ParsedArguments::showMemoryMaps, "Error reading memory maps: "},
        {&ParsedArguments::showLimits, "Error reading resource limits: "},
        {&ParsedArguments::showCgroupInfo, "Error reading cgroup info: "},
        {&ParsedArguments::showAffinity, "Error reading CPU affinity: "},
        {&ParsedArguments::showPerf, "Error reading performance: "},
    });
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showDescendants = true;
    args.perfDurationMs = 1;
    for (const auto& [section, message] : sections) {
        SCOPED_TRACE(message);
        out.str("");
        err.str("");
        args.*section = true;
        EXPECT_EQ(runCommand(args, analyzer), 1);
        EXPECT_TRUE(err.str().starts_with(message)) << err.str();
        EXPECT_TRUE(out.str().contains("\nNo descendants found.\n")) << out.str();
        args.*section = false;
    }
}

using SectionErrorTest = CliCommandsTest;

TEST_F(SectionErrorTest, UnreadableThreadStatFailsTheSection) {
    mockProc.createDirectoryAt("200/task/200/stat");
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showThreads = true;

    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_EQ(err.str(), "Error reading threads: " + std::make_error_code(std::errc::is_a_directory).message() + "\n");
    EXPECT_FALSE(out.str().contains("\nThreads:\n"));
}

TEST_F(SectionErrorTest, ReportsDeniedAccessWhenCheckingTheProcessAgain) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read the locked stat file";

    const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
    ASSERT_EQ(::mkfifo((dir / "environ").c_str(), 0600), 0);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showEnv = true;
    args.showPerf = true;

    const std::jthread lock([&] {
        std::ofstream env(dir / "environ");
        fs::permissions(dir / "stat", fs::perms::none);
        env << "OWNER=worker";
    });
    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_FALSE(out.str().contains("OWNER=worker"));
    EXPECT_EQ(err.str(), "Error reading environment: Permission denied\n"
                         "Error reading performance: Permission denied\n");
}

using ShowSectionOwnerTest = CliCommandsTest;

TEST_F(ShowSectionOwnerTest, RejectsEnvironmentWhenPidIsReusedDuringRead) {
    const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
    ASSERT_EQ(::mkfifo((dir / "environ").c_str(), 0600), 0);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showEnv = true;

    const std::jthread replace([&] {
        std::ofstream env(dir / "environ");
        fs::rename(dir, analyzer.getProcPath() / "old");
        mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .starttime = 1});
        env << "OWNER=replacement";
    });
    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_TRUE(out.str().contains("worker\n"));
    EXPECT_FALSE(out.str().contains("OWNER=replacement"));
    EXPECT_EQ(err.str(), "Error reading environment: Analyzer: Process not found\n");
}

TEST_F(ShowSectionOwnerTest, MissingProcessDoesNotReportEmptyChildrenOrDescendants) {
    const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
    ASSERT_EQ(::mkfifo((dir / "io").c_str(), 0600), 0);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showChildren = true;
    args.showDescendants = true;

    // The initial record ends with the I/O read, before either section is requested.
    const std::jthread ending([&] {
        const std::ofstream io(dir / "io");
        fs::rename(dir, analyzer.getProcPath() / "old");
    });
    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_FALSE(out.str().contains("No children found."));
    EXPECT_FALSE(out.str().contains("No descendants found."));
    EXPECT_EQ(err.str(), "Error reading children: Analyzer: Process not found\n"
                         "Error reading descendants: Analyzer: Process not found\n");
}

using UsageSamplingTest = MockProcTest;

TEST_F(UsageSamplingTest, PerfWaitsOnce) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    mockProc->buildProcess(workerPid).withName("worker").create();
    ProcessAnalyzer analyzer(mockRootPath);
    ParsedArguments args;
    args.command = "show";
    args.pid = workerPid;
    args.showPerf = true;
    constexpr std::chrono::milliseconds wait{300};
    args.perfDurationMs = wait.count();
    std::ostringstream out;
    const ScopedCoutBuf redirect(out.rdbuf());

    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(runCommand(args, analyzer), 0);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_GE(elapsed, wait);
    EXPECT_LT(elapsed, 2 * wait);
    EXPECT_TRUE(out.str().ends_with("Performance (300 ms sample):\n  CPU:         0.0%\n  I/O:         N/A\n"));
}

TEST_F(CliCommandsTest, PerfFailsWhenThePidIsReusedAfterTheRecordWasRead) {
    mockProc.createSystemStat(MockProc::SystemStatData{});
    const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
    MockProc::ProcStatData stat{.pid = workerPid, .comm = "worker", .starttime = 1};
    mockProc.createStat(workerPid, stat);
    ++stat.starttime;
    mockProc.createProcFile(workerPid, "stat.next", stat.toString());
    mockProc.createProcFile(workerPid, "io.next", "");
    ASSERT_EQ(::mkfifo((dir / "io").c_str(), 0600), 0);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showPerf = true;
    args.perfDurationMs = 1;

    // The record has the original stat by the time it opens io.
    const std::jthread replace([&] {
        const std::ofstream io(dir / "io");
        fs::rename(dir / "stat.next", dir / "stat");
        fs::rename(dir / "io.next", dir / "io");
    });
    EXPECT_EQ(runCommand(args, analyzer), 1);
    EXPECT_FALSE(out.str().contains("Performance"));
    EXPECT_TRUE(err.str().starts_with("Error reading performance: ")) << err.str();
}

// The first reads of the file get another text. None of them can finish before the file for the next one is in place.
std::jthread serveFirstReads(const fs::path& file, std::string text, int reads = 1) {
    const auto withLeft = [file](int left) { return file.string() + "." + std::to_string(left); };
    fs::rename(file, withLeft(0));
    for (int left = 1; left <= reads; ++left) {
        EXPECT_EQ(::mkfifo(withLeft(left).c_str(), 0600), 0);
    }
    fs::rename(withLeft(reads), file);
    return std::jthread([=, text = std::move(text)] {
        for (int left = reads - 1; left >= 0; --left) {
            std::ofstream fifo(file);
            fs::rename(withLeft(left), file);
            fifo << text;
        }
    });
}

TEST_F(UsageSamplingTest, PerfShowsReadsAndWrites) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr unsigned long written = 1'000'000;
    mockProc->buildProcess(workerPid).withName("worker").withIoStats({.writeBytes = written}).create();
    const auto args = parseCommand({"processAnalyzer", "show", "--pid", std::to_string(workerPid), "--perf", "20"});
    ASSERT_TRUE(args.has_value());
    // The process record takes the first read.
    const auto samples = serveFirstReads(mockRootPath / std::to_string(workerPid) / "io", MockProc::ProcIoStats{}.toString(), 2);
    const auto output = commandOutput(mockRootPath, *args);
    EXPECT_TRUE(std::regex_search(output, std::regex(
        "\nPerformance \\(20 ms sample\\):\n  CPU:         0\\.0%\n  Read:        0 bytes/s\n  Write:       [1-9][0-9]* bytes/s\n$"))) << output;
}

TEST_F(UsageSamplingTest, TopRanksTheBusiestProcessFirst) {
    const auto args = parseCommand({"processAnalyzer", "top", "--count", "1", "--output", "json"});
    ASSERT_TRUE(args);
    mockProc->createSystemStat(MockProc::SystemStatData{});
    mockProc->createStat(parentPid, {.pid = parentPid, .comm = "idle"});
    MockProc::ProcStatData worker{.pid = workerPid, .comm = "busy"};
    const auto first = worker.toString();
    constexpr unsigned long busyTicks = 100;
    worker.utime = busyTicks;
    mockProc->createStat(workerPid, worker);
    const auto change = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", first);

    const auto output = commandOutput(mockRootPath, *args);
    constexpr std::string_view prefix = R"([{"pid": 200, "cpu_percent": )";
    ASSERT_TRUE(output.starts_with(prefix)) << output;
    EXPECT_GT(std::stod(output.substr(prefix.size())), 0.0);
    EXPECT_EQ(std::ranges::count(output, '{'), 1) << output;
}

TEST_F(UsageSamplingTest, TopByIoAddsReadsAndWrites) {
    constexpr unsigned long unit = 1'000'000;
    constexpr int bothPid = 300;
    const auto zero = MockProc::ProcIoStats{}.toString();
    for (const bool json : {false, true}) {
        SCOPED_TRACE(json ? "json" : "table");
        mockProc->buildProcess(parentPid).withName("reader").withIoStats({.readBytes = 4 * unit}).create();
        mockProc->buildProcess(workerPid).withName("writer").withIoStats({.writeBytes = 4 * unit}).create();
        mockProc->buildProcess(bothPid).withName("both").withIoStats({.readBytes = 3 * unit, .writeBytes = 3 * unit}).create();
        const auto args = json ? parseCommand({"processAnalyzer", "top", "--io", "--output", "json"})
                               : parseCommand({"processAnalyzer", "top", "--io"});
        ASSERT_TRUE(args);
        std::vector<std::jthread> firstReads;
        for (const int pid : {parentPid, workerPid, bothPid}) {
            firstReads.push_back(serveFirstReads(mockRootPath / std::to_string(pid) / "io", zero));
        }
        const auto output = commandOutput(mockRootPath, *args);

        // Each process has its own time between two reads, so the printed rates decide which order is right.
        const std::regex row(json
            ? R"("read_bytes_per_sec": ([0-9]+), "write_bytes_per_sec": ([0-9]+), "name": "([a-z]+))"
            : R"(\n[0-9]+ +([0-9]+) +([0-9]+) +([a-z]+))");
        std::vector<unsigned long long> sums;
        for (std::sregex_iterator match(output.begin(), output.end(), row), end; match != end; ++match) {
            const auto read = std::stoull((*match)[1]);
            const auto written = std::stoull((*match)[2]);
            EXPECT_EQ(read > 0, (*match)[3] != "writer") << output;
            EXPECT_EQ(written > 0, (*match)[3] != "reader") << output;
            sums.push_back(read + written);
        }
        EXPECT_EQ(sums.size(), 3U) << output;
        EXPECT_TRUE(std::ranges::is_sorted(sums, std::greater{})) << output;
    }
}

TEST_F(UsageSamplingTest, TopReadsDetailsOnlyForDisplayedRows) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr int limit = 5;
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    for (int pid = 1; pid <= limit + 1; ++pid) {
        mockProc->buildProcess(pid).withName("worker").create();
        const auto status = mockRootPath / std::to_string(pid) / "status";
        ASSERT_GE(::inotify_add_watch(events.get(), status.c_str(), IN_OPEN | IN_CLOSE_NOWRITE), 0);
    }
    ProcessAnalyzer analyzer(mockRootPath);
    ParsedArguments args;
    args.command = "top";
    args.topCount = limit;
    std::ostringstream out;
    const ScopedCoutBuf redirect(out.rdbuf());
    EXPECT_EQ(runCommand(args, analyzer), 0);
    EXPECT_EQ(std::ranges::count(out.str(), '\n'), limit + 2);

    int opens = 0;
    while (true) {
        inotify_event event{};
        const auto size = ::read(events.get(), &event, sizeof(event));
        if (size < 0 && errno == EAGAIN) break;
        ASSERT_EQ(size, static_cast<ssize_t>(sizeof(event)));
        if ((event.mask & IN_OPEN) != 0U) ++opens;
    }
    EXPECT_LE(opens, limit);
}

TEST_F(UsageSamplingTest, TopDropsPidReusedBetweenFilterAndSample) {
    mockProc->buildProcess(parentPid).withName("parent").create();
    constexpr int otherPid = 300;
    mockProc->buildProcess(otherPid).withName("other worker").create();
    const auto dir = mockRootPath / std::to_string(workerPid);
    MockProc::ProcStatData stat{.pid = workerPid, .comm = "worker", .starttime = 1};
    mockProc->createStat(workerPid, stat);
    ++stat.starttime;
    mockProc->createProcFile(workerPid, "stat.next", stat.toString());
    mockProc->createProcFile(workerPid, "status.next", "");
    ASSERT_EQ(::mkfifo((dir / "status").c_str(), 0600), 0);
    ProcessAnalyzer analyzer(mockRootPath);
    ParsedArguments args;
    args.command = "top";
    args.topByIo = true;
    args.name = "worker";
    args.outputFormat = "json";
    std::ostringstream out;
    const ScopedCoutBuf redirect(out.rdbuf());

    // The filter has read the original stat by the time it opens status.
    std::jthread replace([&] {
        std::ofstream status(dir / "status");
        fs::rename(dir / "stat.next", dir / "stat");
        fs::rename(dir / "status.next", dir / "status");
    });
    EXPECT_EQ(runCommand(args, analyzer), 0);
    EXPECT_EQ(out.str(), "[{\"pid\": 300, \"read_bytes_per_sec\": null, \"write_bytes_per_sec\": null, "
                         "\"name\": \"other worker\"}]\n");
}

TEST_F(UsageSamplingTest, FilteredTopShowsTheNameAfterTheSample) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    MockProc::ProcStatData stat{.pid = workerPid, .comm = "bash", .starttime = 1};
    const auto original = stat.toString();
    stat.comm = "python3";
    ProcessAnalyzer analyzer(mockRootPath);
    ParsedArguments args;
    args.command = "top";
    args.pid = workerPid;
    for (const bool byIo : {false, true}) {
        SCOPED_TRACE(byIo ? "I/O" : "CPU");
        args.topByIo = byIo;
        mockProc->createStat(workerPid, stat);
        // Only the filter and the first sample see the shell before it calls exec.
        const auto shell = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", original, 2);
        std::ostringstream out;
        const ScopedCoutBuf redirect(out.rdbuf());
        EXPECT_EQ(runCommand(args, analyzer), 0);
        EXPECT_EQ(out.str(), byIo ? "=== Top processes by disk I/O (500 ms sample) ===\n"
                                    "PID            Read B/s      Write B/s  NAME\n"
                                    "200                 N/A            N/A  python3\n"
                                  : "=== Top processes by CPU (500 ms sample) ===\n"
                                    "PID          CPU%  NAME\n"
                                    "200           0.0  python3\n");
    }
}

TEST_F(UsageSamplingTest, TopDropsPidReusedAfterTheSample) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    mockProc->buildProcess(parentPid).withName("idle").create();
    MockProc::ProcStatData stat{.pid = workerPid, .comm = "worker", .starttime = 1};
    const auto original = stat.toString();
    ++stat.starttime;
    mockProc->createStat(workerPid, stat);
    const auto args = parseCommand({"processAnalyzer", "top", "--output", "json"});
    ASSERT_TRUE(args.has_value());
    // Both samples see the original process, the search for its name finds the new one.
    const auto samples = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", original, 2);
    EXPECT_EQ(commandOutput(mockRootPath, *args), "[{\"pid\": 100, \"cpu_percent\": 0, \"name\": \"idle\"}]\n");
}

TEST_F(CliCommandsTest, PortsAreShown) {
    mockProc.createFdDir(parentPid, {{2, "socket:[10001]"}, {3, "socket:[10002]"}, {4, "socket:[10003]"}});
    mockProc.createSymlinkAt("net", "100/net"); // on Linux a link to self/net
    constexpr bool littleEndian = std::endian::native == std::endian::little;
    const std::string loopback4 = littleEndian ? "0100007F" : "7F000001";
    const std::string loopback6 = littleEndian ? "00000000000000000000000001000000" : "00000000000000000000000000000001";
    const std::string rest = " 00000000:00000000 00:00000000 00000000 1000 0 ";
    mockProc.createFileAt("100/net/tcp", "header\n0: " + loopback4 + ":1F90 " + loopback4 + ":0050 01" + rest + "10001\n");
    mockProc.createFileAt("100/net/tcp6",
        "header\n0: " + loopback6 + ":1F90 00000000000000000000000000000000:0000 0A" + rest + "10002\n"
        "1: FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF:FFFF FFFFFFFFFFFFFFFFFFFFFFFF00000000:FFFF 01" + rest + "10003\n");
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showNetworkConnections = true;
    expectSuccess();

    const auto output = out.str();
    EXPECT_EQ(output.substr(std::min(output.find("\nNetwork"), output.size())),
        "\nNetwork Connections:\n"
        "  Proto    Local Address                                   Remote Address                          State\n"
        "  ------------------------------------------------------------------------------------------------------------\n"
        "  TCP      127.0.0.1:8080                                  127.0.0.1:80                            ESTABLISHED\n"
        "  TCP6     [::1]:8080                                      *:*                                     LISTEN\n"
        "  TCP6     [ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff]:65535 [ffff:ffff:ffff:ffff:ffff:ffff::]:65535 ESTABLISHED\n");
}

TEST_F(CliCommandsTest, DescendantsAsTree) {
    constexpr int grandchildPid = 300;
    mockProc.buildProcess(grandchildPid).withName("grandchild").withParent(workerPid)
        .withCmdline({"grandchild", "--leaf"}).create();
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showDescendants = true;
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("\nDescendants:\n100 parent\n  200 worker\n    300 grandchild\n")) << out.str();

    args.noTruncateCmdline = true;
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("\n    300 grandchild  grandchild --leaf\n")) << out.str();
}

TEST_F(SectionErrorTest, DescendantsFitInMemoryForOneSetOfCommandLines) {
    constexpr int children = 16;
    constexpr std::size_t mib = 1024UZ * 1024UZ;
    mockProc.createFileAt("cmdline", std::string(mib, 'x'));
    for (int pid = workerPid + 1; pid <= workerPid + children; ++pid) {
        mockProc.createStat(pid, {.pid = pid, .comm = "child", .ppid = parentPid});
        mockProc.createSymlinkAt(std::to_string(pid) + "/cmdline", "../cmdline");
    }
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showDescendants = true;

    // Allow 16 MiB of command lines and 8 MiB for the rest of the report.
    rlim_t pages = 0;
    ASSERT_TRUE(std::ifstream("/proc/self/statm") >> pages);
    constexpr rlim_t budget = 24 * mib;
    const auto limit = (pages * ::sysconf(_SC_PAGESIZE)) + budget;
    const rlimit memory{.rlim_cur = limit, .rlim_max = limit};
    EXPECT_EXIT({
        if (::setrlimit(RLIMIT_AS, &memory) != 0) ::_exit(2);
        ::_exit(runCommand(args, analyzer) == 0 && out.str().ends_with("  216 child\n") ? 0 : 1);
    }, testing::ExitedWithCode(0), "");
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

#ifndef SYS_clone3
#define SYS_clone3 SYS_clone // An older C library knows and uses only clone().
#endif

// Makes every start of a thread in this process fail with `error`.
bool refuseThreads(unsigned error) {
    std::array filter{
        sock_filter{.code = BPF_LD | BPF_W | BPF_ABS, .jt = 0, .jf = 0, .k = offsetof(seccomp_data, nr)},
        sock_filter{.code = BPF_JMP | BPF_JEQ | BPF_K, .jt = 1, .jf = 0, .k = SYS_clone3},
        sock_filter{.code = BPF_JMP | BPF_JEQ | BPF_K, .jt = 0, .jf = 1, .k = SYS_clone},
        sock_filter{.code = BPF_RET | BPF_K, .jt = 0, .jf = 0, .k = SECCOMP_RET_ERRNO | error},
        sock_filter{.code = BPF_RET | BPF_K, .jt = 0, .jf = 0, .k = SECCOMP_RET_ALLOW},
    };
    const sock_fprog program{.len = filter.size(), .filter = filter.data()};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}

using SystemWithoutThreadsTest = CliCommandsTest;

TEST_F(SystemWithoutThreadsTest, PrintsReport) {
    populateSystemTree();
    args.command = "system";
    // A thread limit answers with EAGAIN, a container whose filter does not know clone3() with EPERM.
    for (const auto& [error, json] : {std::pair{EAGAIN, false}, {EPERM, false}, {EPERM, true}}) {
        const auto section = json ? "\"system_activity_rates\"" : "=== System Activity Rates (200 ms sample) ===";
        SCOPED_TRACE(std::strerror(error));
        EXPECT_EXIT({
            if (!refuseThreads(error)) ::_exit(2);
            if (json) args.outputFormat = "json";
            err.str(""); // GoogleTest warns here when a thread of an earlier test is still ending.
            // A measurement that fails leaves its message behind.
            ::_exit(runCommand(args, analyzer) == 0 && out.str().contains(section) && err.str().empty() ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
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

class WatchFrameTest : public CliCommandsTest {
    utils::ScopedFd terminal{::posix_openpt(O_RDWR | O_NOCTTY)};

    void SetUp() override {
        CliCommandsTest::SetUp();
        if (terminal.get() < 0) GTEST_SKIP() << "No pseudoterminal is available";
        args.watchIntervalSeconds = 0;
    }

protected:
    // Gives stdout back before the assertions, so that the terminal does not swallow their messages.
    int runOnTerminal() {
        const StdoutFdCapture captureFd;
        EXPECT_EQ(::dup2(terminal.get(), STDOUT_FILENO), STDOUT_FILENO);
        return runCommand(args, analyzer);
    }
};

TEST_F(WatchFrameTest, SamplesBeforeClearingTheTerminal) {
    // An early clear would take stat away from the sample still to come.
    class FrameBuffer : public StopOnSecondMarkerBuf {
    public:
        explicit FrameBuffer(fs::path path) : StopOnSecondMarkerBuf("\n"), stat(std::move(path)) {}

        int_type overflow(int_type ch) override {
            if (str().empty()) fs::remove(stat);
            return StopOnSecondMarkerBuf::overflow(ch);
        }

    private:
        fs::path stat;
    };

    for (const auto* command : {"top", "system"}) {
        SCOPED_TRACE(command);
        populateSystemTree();
        args.command = command;
        err.str("");
        FrameBuffer buffer(analyzer.getProcPath() / "stat");
        const ScopedCoutBuf redirect(&buffer);
        EXPECT_EQ(runOnTerminal(), 1);
        EXPECT_TRUE(buffer.str().starts_with("\033[2J\033[H=== ")) << buffer.str();
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
    }
}

TEST_F(WatchFrameTest, FailedTopSampleLeavesTheScreenIntact) {
    args.command = "top";
    EXPECT_EQ(runOnTerminal(), 1);
    EXPECT_TRUE(err.str().starts_with("Error sampling process CPU usage: ")) << err.str();
    EXPECT_TRUE(out.str().empty()) << out.str();
}

TEST_F(WatchFrameTest, ReportWithoutWatchLeavesTheScreenIntact) {
    populateSystemTree();
    args.watchIntervalSeconds.reset();
    for (const auto& [command, byMemory] : std::to_array<std::pair<const char*, bool>>({
             {"system", false}, {"top", false}, {"top", true},
         })) {
        SCOPED_TRACE(command);
        out.str("");
        args.command = command;
        args.topByMem = byMemory;
        EXPECT_EQ(runOnTerminal(), 0);
        EXPECT_TRUE(out.str().starts_with("=== ")) << out.str();
    }
}

TEST_F(CliCommandsTest, WatchFlushesAFrameBeforeThePause) {
    using Clock = std::chrono::steady_clock;
    class FrameBuffer : public StopOnSecondMarkerBuf {
    public:
        using StopOnSecondMarkerBuf::StopOnSecondMarkerBuf;
        std::optional<Clock::time_point> flushed;
        std::optional<Clock::duration> pause;

        int sync() override {
            flushed = Clock::now();
            return 0;
        }

        int_type overflow(int_type ch) override {
            if (flushed && !pause) pause = Clock::now() - *flushed;
            return StopOnSecondMarkerBuf::overflow(ch);
        }
    };
    args.command = "top";
    args.topByMem = true;
    args.watchIntervalSeconds = 1;
    FrameBuffer buffer("=== Top processes by resident memory ===\n");
    int result = 0;
    {
        // On a terminal every frame starts with a flush of its own.
        const StdoutFdCapture captureFd;
        const ScopedCoutBuf redirect(&buffer);
        result = runCommand(args, analyzer);
    }
    EXPECT_EQ(result, 1);

    ASSERT_TRUE(buffer.pause);
    EXPECT_GE(*buffer.pause, std::chrono::seconds(1));
}

TEST_F(CliCommandsTest, EveryFrameOfWatchMeasuresAgain) {
    static constexpr int newPid = 300;
    // The first flush ends a frame and changes the system, the second one stops the command.
    class FrameBuffer : public std::stringbuf {
    public:
        explicit FrameBuffer(MockProc& mock) : proc(mock) {}

    protected:
        int sync() override {
            if (std::exchange(changed, true)) return -1;
            proc.buildProcess(newPid).withName("newcomer").create();
            proc.createFileAt("loadavg", "87.65 0 0 1/2 200\n");
            return 0;
        }

    private:
        MockProc& proc;
        bool changed = false;
    };
    args.watchIntervalSeconds = 0;
    const StdoutFdCapture captureFd; // On a terminal every frame starts with a flush of its own.
    for (const auto& [command, byMemory, value] : {
             std::tuple{"system", false, "87.65"}, {"top", false, "newcomer"}, {"top", true, "newcomer"},
         }) {
        SCOPED_TRACE(std::string(command) + (byMemory ? " --mem" : ""));
        populateSystemTree();
        fs::remove_all(fs::path(mockProc.getPath()) / std::to_string(newPid));
        args.command = command;
        args.topByMem = byMemory;
        FrameBuffer frames(mockProc);
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runCommand(args, analyzer), 1);
        EXPECT_TRUE(frames.str().contains(value)) << frames.str();
    }
}

TEST_F(CliCommandsTest, NoScreenCodesInFiles) {
    populateSystemTree();
    args.watchIntervalSeconds = 0;
    const StdoutFdCapture captureFd;
    const std::string cpuTitle = "=== Top processes by CPU (500 ms sample) ===\n";
    const std::string memoryTitle = "=== Top processes by resident memory ===\n";
    const std::string systemTitle = "=== System Information ===\n";
    for (const auto& title : {systemTitle, memoryTitle, cpuTitle}) {
        SCOPED_TRACE(title);
        args.command = title == systemTitle ? "system" : "top";
        args.topByMem = title == memoryTitle;
        err.str("");
        StopOnSecondMarkerBuf frames(title);
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runCommand(args, analyzer), 1);
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
        EXPECT_FALSE(frames.str().contains('\033')) << frames.str();
        EXPECT_TRUE(frames.str().starts_with(title)) << frames.str();
        EXPECT_TRUE(frames.str().ends_with("\n\n" + title)) << frames.str();
        EXPECT_FALSE(frames.str().ends_with("\n\n\n" + title)) << frames.str();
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

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 200, \"resident_kb\": 300, \"name\": \"worker\"}, "
                         "{\"pid\": 100, \"resident_kb\": 120, \"name\": \"parent\"}]\n");

    out.str("");
    args.outputFormat.reset();
    args.topCount = 1;
    expectSuccess();
    EXPECT_EQ(out.str(),
        "=== Top processes by resident memory ===\n"
        "PID            RSS (KB)  NAME\n"
        "200                 300  worker\n");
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

TEST_F(SectionErrorTest, TopByMemoryDoesNotOpenOtherProcesses) {
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    const auto otherStat = analyzer.getProcPath() / std::to_string(workerPid) / "stat";
    ASSERT_GE(::inotify_add_watch(events.get(), otherStat.c_str(), IN_OPEN), 0);
    args.command = "top";
    args.topByMem = true;
    args.pid = parentPid;
    expectSuccess();

    inotify_event event{};
    ASSERT_EQ(::read(events.get(), &event, sizeof(event)), -1);
    EXPECT_EQ(errno, EAGAIN);
}

TEST_F(CliCommandsTest, TopByIoShowsUnreadableCountersLast) {
    mockProc.createProcFile(workerPid, "io", "read_bytes: 0\nwrite_bytes: 0\n");
    args.command = "top";
    args.topByIo = true;

    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("0              0  worker\n100                 N/A            N/A  parent\n")) << out.str();

    out.str("");
    args.outputFormat = "json";
    expectSuccess();
    EXPECT_EQ(out.str(), "[{\"pid\": 200, \"read_bytes_per_sec\": 0, \"write_bytes_per_sec\": 0, \"name\": \"worker\"}, "
                         "{\"pid\": 100, \"read_bytes_per_sec\": null, \"write_bytes_per_sec\": null, \"name\": \"parent\"}]\n");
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
    const ChildProcess child;
    analyzer.setProcPath("/proc");
    args.command = "signal";
    args.pid = child.pid();
    args.signalNumber = 0;
    expectSuccess();
    EXPECT_EQ(out.str(), "Process " + std::to_string(child.pid()) + " exists and can be signaled.\n");
}

TEST_F(CliCommandsTest, AffinityPrintsTheCpusOfTheKernel) {
    const ChildProcess child;
    analyzer.setProcPath("/proc");
    args.command = "affinity";
    args.pid = child.pid();
    std::ranges::iota(args.affinityCpus.emplace(CPU_SETSIZE), 0); // more than this machine has
    expectSuccess();

    cpu_set_t mask;
    ASSERT_EQ(::sched_getaffinity(child.pid(), sizeof(mask), &mask), 0);
    std::string expected = "Set CPU affinity of the main thread of process " + std::to_string(child.pid()) + " to";
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (CPU_ISSET(static_cast<size_t>(cpu), &mask) != 0) expected += " " + std::to_string(cpu);
    }
    EXPECT_EQ(out.str(), expected + ".\n");
}

class TerminalTextTest : public CliCommandsTest {
protected:
    static void expectNoRawControlBytes(std::string_view text) {
        constexpr unsigned char firstPrintable = 0x20U;
        constexpr unsigned char delByte = 0x7FU;
        for (std::size_t i = 0; i < text.size(); ++i) {
            const auto byte = static_cast<unsigned char>(text[i]);
            EXPECT_FALSE(byte < firstPrintable && text[i] != '\n')
                << "raw control byte 0x" << std::hex << static_cast<unsigned int>(byte)
                << " at offset " << std::dec << i << " in:\n" << text;
            EXPECT_NE(byte, delByte) << "raw DEL byte at offset " << i;
        }
    }
};

TEST_F(TerminalTextTest, OnlyTerminalFormatsEscapeDirectionControls) {
    mockProc.buildProcess(parentPid).withName("x\u202ey").create();
    args.selectedColumns.clear();
    for (const auto* format : {"table", "vertical", "tree", "csv", "json"}) {
        SCOPED_TRACE(format);
        args.outputFormat = format;
        out.str("");
        expectSuccess();
        const bool raw = args.outputFormat == "csv" || args.outputFormat == "json";
        EXPECT_EQ(out.str().contains("\u202e"), raw) << out.str();
    }
}

TEST_F(TerminalTextTest, ListTableEscapesProcessTextAndPreservesWideNumbers) {
    constexpr int evilPid = 300;
    constexpr int exactVmPid = 301;
    constexpr int expectedLineCount = 6;
    mockProc.buildProcess(evilPid)
        .withName("bad\nname")
        .withCmdline({"app", "\x1b[31mred\x1b[0m"})
        .withStatusField("VmSize", "12345678901 kB")
        .withStatusField("Threads", "4")
        .create();
    mockProc.buildProcess(exactVmPid)
        .withName("exact")
        .withCmdline({"tool", "--arg"})
        .withStatusField("VmSize", "1234567890 kB")
        .withStatusField("Threads", "8")
        .create();

    args.selectedColumns = {"pid", "name", "vm", "threads", "cmdline"};
    args.noTruncateCmdline = true;
    expectSuccess();

    const std::string output = out.str();
    expectNoRawControlBytes(output);
    EXPECT_NE(output.find("bad\\nname"), std::string::npos) << output;
    EXPECT_NE(output.find("\\x1b[31mred\\x1b[0m"), std::string::npos) << output;
    EXPECT_NE(output.find("12345678901 4"), std::string::npos) << output;
    EXPECT_NE(output.find("1234567890 8"), std::string::npos) << output;
    EXPECT_EQ(output.find("123456789~"), std::string::npos) << output;
    EXPECT_EQ(output.find("12345678908"), std::string::npos) << output;
    // Header + separator + 4 processes = 6 lines (newline in name did not split a row).
    EXPECT_EQ(std::ranges::count(output, '\n'), expectedLineCount) << output;
}

TEST_F(TerminalTextTest, ListTreeHonorsSortByAndEscapesText) {
    constexpr int secondRootPid = 150;
    constexpr int smallSiblingPid = 210;
    constexpr int bigSiblingPid = 220;
    mockProc.buildProcess(secondRootPid)
        .withName("big\x1b[31mroot")
        .withStatusField("VmRSS", "900 kB")
        .create();
    mockProc.buildProcess(smallSiblingPid)
        .withName("small-kid")
        .withParent(parentPid)
        .withStatusField("VmRSS", "50 kB")
        .create();
    mockProc.buildProcess(bigSiblingPid)
        .withName("big\nkid")
        .withParent(parentPid)
        .withCmdline({"kid", "\x1b[32mhi"})
        .withStatusField("VmRSS", "800 kB")
        .create();

    args.outputFormat = "tree";
    args.sortBy = ProcessSortField::rss;
    args.sortOrder = SortOrder::desc;
    args.noTruncateCmdline = true;
    expectSuccess();

    const std::string output = out.str();
    expectNoRawControlBytes(output);
    EXPECT_NE(output.find("150 big\\x1b[31mroot"), std::string::npos) << output;
    EXPECT_NE(output.find("220 big\\nkid  kid \\x1b[32mhi"), std::string::npos) << output;

    // Higher-RSS root (150, 900 KB) appears before lower-RSS root (100, 120 KB).
    EXPECT_LT(output.find("150 big\\x1b[31mroot"), output.find("100 parent")) << output;
    // Siblings under parent 100 are ordered by descending RSS: 220 (800), 200 (300), 210 (50).
    const auto pos220 = output.find("  220 big\\nkid");
    const auto pos200 = output.find("  200 worker");
    const auto pos210 = output.find("  210 small-kid");
    ASSERT_NE(pos220, std::string::npos) << output;
    ASSERT_NE(pos200, std::string::npos) << output;
    ASSERT_NE(pos210, std::string::npos) << output;
    EXPECT_LT(pos220, pos200) << output;
    EXPECT_LT(pos200, pos210) << output;

    // Without --sort-by, default PID ordering is kept.
    out.str("");
    args.sortBy.reset();
    args.sortOrder = SortOrder::asc;
    args.noTruncateCmdline = false;
    expectSuccess();
    const std::string defaultOrder = out.str();
    EXPECT_LT(defaultOrder.find("100 parent"), defaultOrder.find("150 big\\x1b[31mroot"))
        << defaultOrder;
    EXPECT_LT(defaultOrder.find("  200 worker"), defaultOrder.find("  210 small-kid"))
        << defaultOrder;
    EXPECT_LT(defaultOrder.find("  210 small-kid"), defaultOrder.find("  220 big\\nkid"))
        << defaultOrder;
}

TEST_F(TerminalTextTest, ShowPrintsEverySectionEscaped) {
    constexpr int targetPid = 400;
    constexpr int threadId = 401;
    constexpr int openFd = 12;
    constexpr unsigned long userTicks = 120;
    constexpr unsigned long kernelTicks = 35;
    mockProc.buildProcess(targetPid)
        .withName("app\x1b[31m\n")
        .withCmdline({"app", "\t\x1b[32marg"})
        .withExe("/tmp/exe\x1b[33mpath")
        .withCwd("/tmp/cwd\tdir")
        .withFd(openFd, "/tmp/open\x1b[34mfile")
        .withEnviron({{"KEY", "val\n\x1b[35m"}, {"LANG", "C"}})
        .withMaps({
            MockProc::ProcMapEntry{
                .addressRange = "558b990d8000-558b990da000",
                .perms = "r--p",
                .pathname = "/lib/\x1b[36mfoo.so",
            },
            MockProc::ProcMapEntry{
                .addressRange = "ffffffffffffffff-ffffffffffffffff",
                .perms = "rw-p",
                .pathname = "[max]",
            },
        })
        .create();

    MockProc::AddThreadOptions threadOpts;
    threadOpts.name = "thr\x1b[31m\t1";
    threadOpts.statData.state = 'D';
    threadOpts.statData.utime = userTicks;
    threadOpts.statData.stime = kernelTicks;
    mockProc.addThread(targetPid, threadId, threadOpts);
    mockProc.createProcFile(targetPid, "limits",
        "Limit                     Soft Limit           Hard Limit           Units     \n"
        "Max open files            1024                 524288               files     \n"
        "Max nice priority         0                    40                   \n");
    mockProc.createProcFile(targetPid, "cgroup", "7:cpu,cpuacct:/slice/\x1b[31munit\tname\n0::/init.scope\n");

    args.command = "show";
    args.pid = targetPid;
    args.selectedColumns.clear();
    args.showOpenFiles = true;
    args.showThreads = true;
    args.showEnv = true;
    args.showMemoryMaps = true;
    args.showLimits = true;
    args.showCgroupInfo = true;
    expectSuccess();
    EXPECT_EQ(out.str(),
        "PID:               400\n"
        "PPID:              1\n"
        "UID:               N/A\n"
        "User:              Unknown\n"
        "Name:              app\\x1b[31m\\n\n"
        "State:             R\n"
        "Nice Value:        0\n"
        "RSS Memory:        0 KB\n"
        "Virtual Memory:    0 KB\n"
        "Threads:           1\n"
        "Start Time (UTC):  N/A\n"
        "Elapsed Time:      N/A\n"
        "Executable Path:   /tmp/exe\\x1b[33mpath\n"
        "Working Directory: /tmp/cwd\\tdir\n"
        "CPU User Time:     0 ticks\n"
        "CPU Kernel Time:   0 ticks\n"
        "IO Read:           N/A\n"
        "IO Write:          N/A\n"
        "Command:           app \\t\\x1b[32marg\n"
        "\nOpen Files:\n"
        "  fd  12: /tmp/open\\x1b[34mfile\n"
        "\nThreads:\n"
        "  TID      State User ticks   Kernel ticks Name\n"
        "  ---------------------------------------------------------\n"
        "  401      D     120          35           thr\\x1b[31m\\t1\n"
        "\nEnvironment Variables:\n"
        "  KEY=val\\n\\x1b[35m\n"
        "  LANG=C\n"
        "\nMemory Maps:\n"
        "  Address Range                     Perms  Pathname\n"
        "  --------------------------------------------------------------------------\n"
        "  558b990d8000-558b990da000         r--p   /lib/\\x1b[36mfoo.so\n"
        "  ffffffffffffffff-ffffffffffffffff rw-p   [max]\n"
        "\nResource Limits:\n"
        "  Limit                     Soft Limit           Hard Limit           Units\n"
        "  -----------------------------------------------------------------------------\n"
        "  Max open files            1024                 524288               files\n"
        "  Max nice priority         0                    40                   \n"
        "\nCgroup Membership:\n"
        "  7:cpu,cpuacct:/slice/\\x1b[31munit\\tname\n"
        "  0::/init.scope\n");
}

TEST_F(TerminalTextTest, TopByMemoryKeepsEqualSizesInPidOrder) {
    constexpr int processCount = 40;
    for (int pid = 1; pid <= processCount; ++pid) {
        mockProc.buildProcess(pid).withStatusField("VmRSS", "400 kB").create();
    }
    args.command = "top";
    args.topByMem = true;
    args.topCount = processCount;
    expectSuccess();

    const std::string output = out.str();
    std::size_t pos = 0;
    for (int pid = 1; pid <= processCount; ++pid) {
        pos = output.find("\n" + std::to_string(pid) + " ", pos);
        ASSERT_NE(pos, std::string::npos) << output;
    }
}

TEST_F(TerminalTextTest, TopSystemAndSummaryEscapeControlBytes) {
    constexpr int oddPid = 500;
    constexpr int topLimit = 5;
    constexpr unsigned long long rxBytes = 10;
    constexpr unsigned long long txBytes = 20;
    MockProc::ProcStatData oddStat;
    oddStat.pid = oddPid;
    oddStat.comm = "top\x1b[31m\napp\u2066";
    oddStat.state = '\x1b';
    mockProc.createStat(oddPid, oddStat);
    mockProc.createStatus(oddPid, {{"VmRSS", "500 kB"}, {"VmSize", "5000 kB"}});

    populateSystemTree();
    args.command = "top";
    args.topCount = topLimit;
    for (bool byMem : {true, false}) {
        args.topByMem = byMem;
        expectSuccess();
        expectNoRawControlBytes(out.str());
        EXPECT_NE(out.str().find("top\\x1b[31m\\napp"), std::string::npos) << out.str();
        EXPECT_NE(out.str().find("\\xe2\\x81\\xa6"), std::string::npos) << out.str();
        out.str("");
    }

    args.command = "summary";
    expectSuccess();
    expectNoRawControlBytes(out.str());
    EXPECT_NE(out.str().find("\\x1b"), std::string::npos) << out.str();

    // System report escapes mount points, device names, interface names, and hostname.
    out.str("");
    mockProc.createFileAt("sys/kernel/hostname", "host\x1b[31mname\n");
    mockProc.createDirectoryAt("mnt_a\nb");
    const std::string encodedMount = mockProc.getPath() + "/mnt_a\\012b";
    mockProc.createFileAt("mounts", "/dev/sda\\033x " + encodedMount + " ext4 rw 0 0\n");
    mockProc.createNetDev({
        MockProc::NetDevStats{
            .interface = "eth\x1b[31m0",
            .rx_bytes = rxBytes,
            .rx_packets = 1,
            .tx_bytes = txBytes,
            .tx_packets = 2,
        },
    });
    mockProc.createFileAt("diskstats", "   8       0 sd\x1b[31ma 10 0 20 1 30 0 40 2 0 3 3\n");

    args.command = "system";
    expectSuccess();
    const std::string sysOut = out.str();
    expectNoRawControlBytes(sysOut);
    EXPECT_NE(sysOut.find("host\\x1b[31mname"), std::string::npos) << sysOut;
    EXPECT_NE(sysOut.find("/dev/sda\\x1bx"), std::string::npos) << sysOut;
    EXPECT_NE(sysOut.find("/mnt_a\\nb"), std::string::npos) << sysOut;
    EXPECT_NE(sysOut.find("eth\\x1b[31m0"), std::string::npos) << sysOut;
    EXPECT_NE(sysOut.find("sd\\x1b[31ma"), std::string::npos) << sysOut;
}

TEST_F(TerminalTextTest, MachineFormatsAndFieldKeepRawValues) {
    constexpr int rawPid = 600;
    mockProc.buildProcess(rawPid)
        .withName("raw\tname")
        .withCmdline({"bin", "\x1b[31mred"})
        .create();

    args.pid = rawPid;
    args.selectedColumns = {"cmdline"};

    args.singleField = "cmdline";
    expectSuccess();
    EXPECT_EQ(out.str(), "bin \x1b[31mred\n");

    out.str("");
    args.singleField.reset();
    args.outputFormat = "csv";
    expectSuccess();
    EXPECT_EQ(out.str(), "cmdline\nbin \x1b[31mred\n");

    out.str("");
    args.outputFormat = "json";
    expectSuccess();
    EXPECT_NE(out.str().find("\"cmdline\": \"bin \\u001b[31mred\""), std::string::npos) << out.str();

    out.str("");
    args.outputFormat = "ndjson";
    expectSuccess();
    EXPECT_EQ(out.str(), "{\"cmdline\": \"bin \\u001b[31mred\"}\n");
}

} // namespace
