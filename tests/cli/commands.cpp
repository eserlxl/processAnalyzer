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
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/wait.h>
#include <unistd.h>

namespace {

constexpr int parentPid = 100;
constexpr int workerPid = 200;
constexpr int absentPid = 999;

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

    expectSuccess();

    EXPECT_EQ(out.str(), "{\n  \"load_average\": {\"one\": 0.25, \"five\": 0.5, \"fifteen\": 1.5}\n}\n");
}

TEST_F(MachineOutputTest, SystemJsonRepairsNetworkInterfaceNames) {
    mockProc.createFileAt("net/dev", "header\nheader\neth\xFF: 1 2 0 0 0 0 0 0 3 4 0 0\n");
    args.command = "system";
    args.outputFormat = "json";

    expectSuccess();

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
