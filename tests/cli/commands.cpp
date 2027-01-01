// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/command_test.h"
#include "cli/commands.h"
#include "cli/output.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <initializer_list>
#include <iostream>
#include <numeric>
#include <optional>
#include <pwd.h>
#include <regex>
#include <sched.h>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <sys/inotify.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

// The accounts of all tests. For the other direction see getpwuid_r() in tests/analyzer/process_details.cpp.
extern "C" struct passwd* getpwnam(const char* name) {
    static struct passwd account{};
    // Two accounts share a user ID, and one has a number as its name.
    constexpr auto accounts = std::to_array<std::pair<std::string_view, uid_t>>({{"alice", 100}, {"backup", 100}, {"300", 100}, {"latecomer", 100}});
    const auto* const found = std::ranges::find(accounts, name, &std::pair<std::string_view, uid_t>::first);
    if (found == accounts.end()) return nullptr;
    static bool made = false; // This account exists at every second look only.
    if (found->first == "latecomer" && !std::exchange(made, !made)) return nullptr;
    account.pw_uid = found->second;
    return &account;
}

namespace {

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
    constexpr int lowPid = 20;
    mockProc.buildProcess(lowPid).withParent(workerPid).create(); // The last one in the order of parents.

    expectSuccess();

    EXPECT_EQ(out.str(), "20\n100\n200\n");
}

TEST_F(CliCommandsTest, ListFieldWithNoMatches) {
    const auto parsed = parseCommand({"--count=2", "--name", "absent", "--field", "pid"});
    ASSERT_TRUE(parsed) << err.str();

    EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();
    EXPECT_TRUE(out.str().empty());
}

TEST_F(CliCommandsTest, CountLimitsSortedMatches) {
    constexpr int tiedPid = 300;
    constexpr int largePid = 400;
    constexpr int excludedPid = 500;
    mockProc.createStatus(workerPid, {{"Uid", "100 100 100 100"}, {"VmRSS", "300 kB"}});
    mockProc.buildProcess(tiedPid).withName("worker2").withStatusField("Uid", "100 100 100 100")
        .withStatusField("VmRSS", "300 kB").create();
    mockProc.buildProcess(largePid).withName("worker3").withParent(workerPid)
        .withStatusField("Uid", "100 100 100 100").withStatusField("VmRSS", "400 kB").create();
    mockProc.buildProcess(excludedPid).withName("other").withStatusField("VmRSS", "500 kB").create();

    const auto check = [&](std::vector<std::string> words, std::string_view expected) {
        words.insert(words.end(), {"--sort-by", "rss", "--sort-order", "desc", "--count", "2"});
        SCOPED_TRACE(testing::PrintToString(words));
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed) << err.str();
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), expected);
        EXPECT_TRUE(err.str().empty()) << err.str();
    };
    check({"list", "--max-rss", "400", "--columns", "pid"}, "PID\n--------\n400\n200\n");
    check({"name", "worker", "--columns", "pid", "-o", "csv"}, "pid\n400\n200\n");
    check({"list", "--max-rss", "400", "--columns", "pid", "-o", "json"},
          "[\n  {\n    \"pid\": 400\n  },\n  {\n    \"pid\": 200\n  }\n]\n");
    check({"list", "--max-rss", "400", "--columns", "pid", "-o", "ndjson"}, "{\"pid\": 400}\n{\"pid\": 200}\n");
    check({"user", "alice", "--field", "pid"}, "400\n200\n");
    check({"--max-rss", "400", "-o", "tree"}, "200 worker\n  400 worker3\n");
    check({"name", "parent", "--field", "pid"}, "100\n");

    const auto unsorted = parseCommand({"list", "--name", "worker", "--count", "1", "--field", "pid"});
    ASSERT_TRUE(unsorted) << err.str();
    EXPECT_EQ(commandOutput(mockProc.getPath(), *unsorted), "200\n");

    printVerticalProcessDetails(analyzer.getProcessDetails(largePid).value());
    std::cout << '\n';
    printVerticalProcessDetails(analyzer.getProcessDetails(workerPid).value());
    check({"list", "--max-rss", "400", "-o", "vertical"}, out.str());
}

TEST_F(CliCommandsTest, ListingsShowEveryMatchInPidOrder) {
    // More than the 15 rows of a ranking.
    std::string pids;
    for (int pid = 16; pid > 0; --pid) {
        mockProc.buildProcess(pid).withName("many").withStatusField("Uid", "33 33 33 33").create();
        pids += std::format("{}\n", pid);
    }
    for (auto words : std::to_array<std::vector<std::string>>({{"list", "--uid", "33"}, {"name", "many"}, {"user", "33"}})) {
        words.insert(words.end(), {"--sort-order", "desc", "--field", "pid"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed) << err.str();
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), pids);
    }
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

    EXPECT_EQ(result, ExitStatus::error);
    EXPECT_EQ(err.str(), "Error: cannot write the output: " + std::generic_category().message(ENOSPC) + '\n');

    err.str("");
    args.name = "absent";
    original = std::cout.rdbuf(&buffer);
    const int noMatchFlushFailure = runCommand(args, analyzer);
    std::cout.rdbuf(original);

    EXPECT_EQ(noMatchFlushFailure, ExitStatus::error);
    EXPECT_EQ(err.str(), "Error: cannot write the output: " + std::generic_category().message(ENOSPC) + '\n');
}

using HelpOutputTest = CliCommandsTest;

TEST_F(HelpOutputTest, PrintsOnlyUsage) {
    printUsage();
    const auto usage = out.str();
    out.str("");

    args.command = "signal"; // It must send nothing.
    args.showHelp = true;
    expectSuccess();
    EXPECT_EQ(out.str(), usage);
}

TEST_F(HelpOutputTest, ReportsWriteFailure) {
    args.showHelp = true;
    StopOnSecondMarkerBuf buffer("\n");
    const ScopedCoutBuf redirect(&buffer);

    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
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
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_TRUE(err.str().empty()) << err.str();
        EXPECT_EQ(out.str(), expected);
        out.str("");
    }

    args.outputFormat.reset();
    args.singleField = "pid";
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();
    EXPECT_TRUE(out.str().empty());
}

TEST_F(MachineOutputTest, JsonAndNdjsonRepairProcessNames) {
    struct NameCase {
        const char* description;
        const char* name;
        const char* expected;
    };
    constexpr const char* validUtf8 = "\xC2\xA0\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBF"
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

TEST_F(CliCommandsTest, PidListsCombineWithOtherFilters) {
    mockProc.createStatus(workerPid, {{"Uid", "100 100 100 100"}, {"VmRSS", "300 kB"}});
    mockProc.buildProcess(300).withName("worker").withStatusField("Uid", "100 100 100 100")
        .withStatusField("VmRSS", "500 kB").create();
    mockProc.createSymlinkAt("self", "200");
    const auto check = [&](std::vector<std::string> words, std::string_view expected) {
        SCOPED_TRACE(testing::PrintToString(words));
        words.insert(words.end(), {"--field", "pid"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed) << err.str();
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), expected);
    };
    check({"--pid=200,999,100,200"}, "100\n200\n");
    check({"list", "--pid", "100,200", "--sort-by", "rss", "--sort-order", "desc", "--count", "1"}, "200\n");
    check({"user", "alice", "-p", "100,200"}, "200\n");
    check({"name", "WORK", "--pid", "100,200,300"}, "300\n");
    check({"name", "e", "--pid", "100,200"}, "100\n");

    const auto summary = parseCommand({"summary", "--pid", "200,999,100,200", "-o", "json"});
    ASSERT_TRUE(summary);
    const auto output = commandOutput(mockProc.getPath(), *summary);
    EXPECT_TRUE(output.contains(R"("process_count": 2,)")) << output;
    EXPECT_TRUE(output.contains(R"("total_rss_kb": 420,)")) << output;
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, SubtreeIncludesRootAndMatchingDescendants) {
    for (const auto& [pid, parent] : {std::pair{300, workerPid}, {400, 1}}) {
        mockProc.buildProcess(pid).withName("helper").withParent(parent)
            .withStatusField("Uid", "100 100 100 100").withStatusField("VmRSS", "500 kB").create();
    }
    const auto check = [&](std::vector<std::string> words, std::string_view expected) {
        SCOPED_TRACE(testing::PrintToString(words));
        words.insert(words.end(), {"--field", "pid"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), expected);
    };
    check({"list", "--subtree", "100"}, "100\n200\n300\n");
    check({"--subtree=300"}, "300\n");
    check({"name", "HELP", "--subtree", "100", "--pid", "200,300,400"}, "300\n");
    check({"user", "alice", "--subtree", "100"}, "300\n");
    check({"list", "--subtree", "100", "-p", "300"}, "300\n");
    check({"list", "--subtree", "100", "-p", "100,300,400"}, "100\n300\n");

    const auto summary = parseCommand({"summary", "--subtree", "200", "-o", "json"});
    ASSERT_TRUE(summary);
    const auto report = commandOutput(mockProc.getPath(), *summary);
    EXPECT_TRUE(report.contains(R"("process_count": 2,)")) << report;
    EXPECT_TRUE(report.contains(R"("total_rss_kb": 800,)")) << report;

    for (const int pid : {parentPid, workerPid, 300, 400}) mockProc.createIo(pid, {});
    for (auto words : std::to_array<std::vector<std::string>>({{"top"}, {"top", "--io"}})) {
        words.insert(words.end(), {"--subtree", "100", "--sample", "1", "-o", "ndjson"});
        SCOPED_TRACE(testing::PrintToString(words));
        const auto top = parseCommand(words);
        ASSERT_TRUE(top);
        const auto ranking = commandOutput(mockProc.getPath(), *top);
        EXPECT_EQ(std::ranges::count(ranking, '\n'), 3) << ranking;
        for (const int pid : {parentPid, workerPid, 300}) {
            EXPECT_TRUE(ranking.contains(std::format(R"("pid": {},)", pid))) << ranking;
        }
    }
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, SubtreeRejectsReusedPids) {
    // The search opens this file when the tree is known, before it reads a process.
    const auto boot = analyzer.getProcPath() / "stat";
    ASSERT_EQ(::mkfifo(boot.c_str(), 0600), 0);
    args.subtreePid = parentPid;
    args.singleField = "pid";

    const std::jthread replace([&] {
        const std::ofstream writer(boot);
        fs::remove(boot);
        mockProc.createStat(parentPid, {.pid = parentPid, .comm = "new parent", .starttime = 11});
        mockProc.createStat(workerPid, {.pid = workerPid, .comm = "new worker", .ppid = parentPid, .starttime = 12});
    });
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(out.str().empty()) << out.str();
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, SubtreeOfAnEndedProcessReadsNoOther) {
    const utils::ScopedFd notifications(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    ASSERT_GE(notifications.get(), 0);
    ASSERT_GE(::inotify_add_watch(notifications.get(), (analyzer.getProcPath() / "100/stat").c_str(), IN_OPEN), 0);
    std::array<char, 4096> events{};
    for (const auto& [subtreePid, isRead] : {std::pair{absentPid, false}, {parentPid, true}}) {
        for (const auto& command : {std::vector<std::string>{"list"}, {"summary"}, {"top", "--mem"}, {"top", "--sample", "1"}}) {
            SCOPED_TRACE(std::format("{} --subtree {}", command.front(), subtreePid));
            auto words = command;
            words.insert(words.end(), {"--subtree", std::to_string(subtreePid)});
            const auto parsed = parseCommand(words);
            ASSERT_TRUE(parsed);
            EXPECT_EQ(runCommand(*parsed, analyzer), isRead ? ExitStatus::ok : ExitStatus::noMatch);
            EXPECT_EQ(::read(notifications.get(), events.data(), events.size()) > 0, isRead);
        }
    }
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, SubtreeReportsLookupFailure) {
    fs::rename(analyzer.getProcPath() / "100", analyzer.getProcPath() / "old");
    mockProc.createFileAt("100", "");
    args.subtreePid = parentPid;
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_EQ(err.str(), "Error listing processes: Not a directory\n");
    EXPECT_TRUE(out.str().empty()) << out.str();

    for (const auto& [command, option] : {
             std::pair{"summary", "--watch"}, {"top", "--mem"}, {"top", "--watch"}, {"top", "--io"},
         }) {
        SCOPED_TRACE(std::format("{} {}", command, option));
        std::vector<std::string> words{command, option, "--subtree", "100"};
        if (std::string_view(option) == "--watch") words.insert(words.end(), {"--iterations", "1"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        err.str("");
        EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::error);
        EXPECT_EQ(err.str(), "Error reading process snapshot: Not a directory\n");
        EXPECT_TRUE(out.str().empty()) << out.str();
    }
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

class CommandLineFilterTest : public MockProcTest {
protected:
    void expectPid(const char* option, const char* value, int expectedPid) {
        SCOPED_TRACE(option);
        const auto args = parseCommand({"list", option, value, "--field", "pid"});
        ASSERT_TRUE(args);
        EXPECT_EQ(commandOutput(mockRootPath, *args), std::to_string(expectedPid) + "\n");
    }
};

TEST_F(CommandLineFilterTest, EachConnectionFilterSelectsItsProcess) {
    constexpr int tcp6Pid = 300;
    constexpr int udp6Pid = 400;
    mockProc->buildProcess(parentPid).withName("server").withFd(3, "socket:[10001]").withFd(4, "/srv/server.log").create();
    mockProc->buildProcess(workerPid).withName("client").withFd(3, "socket:[10002]").create();
    mockProc->buildProcess(tcp6Pid).withName("server6").withFd(3, "socket:[10003]").create();
    mockProc->buildProcess(udp6Pid).withName("client6").withFd(3, "socket:[10004]").create();
    mockProc->createSocketTable(parentPid, "tcp",
        "header\n"
        "0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    // 10.0.0.10 reads the same in both byte orders, and so do abcd:cdab::100:1 and abcd:cdab::200:2.
    mockProc->createSocketTable(workerPid, "udp",
        "header\n"
        "0: 0100007F:C000 0A00000A:0035 01 00000000:00000000 00:00000000 00000000 1000 0 10002\n");
    // The peer is ::ffff:192.0.0.192.
    const std::string mapped = std::endian::native == std::endian::little ? "FFFF0000" : "0000FFFF";
    mockProc->createSocketTable(tcp6Pid, "tcp6",
        "header\n"
        "0: 00000000000000000000000000000000:1F91 0000000000000000" + mapped + "C00000C0:0051 02 "
        "00000000:00000000 00:00000000 00000000 1000 0 10003\n");
    mockProc->createSocketTable(udp6Pid, "udp6",
        "header\n"
        "0: ABCDCDAB000000000000000001000001:1F92 ABCDCDAB000000000000000002000002:0036 01 "
        "00000000:00000000 00:00000000 00000000 1000 0 10004\n");

    // The summary has no PIDs, so give each process its PID in KB of resident memory.
    for (const int pid : {parentPid, workerPid, tcp6Pid, udp6Pid}) {
        mockProc->createStatus(pid, {{"VmRSS", std::to_string(pid) + " kB"}, {"Uid", "100 100 100 100"}});
        mockProc->createIo(pid, {});
    }
    const auto check = [&](const char* option, const char* value, int pid) {
        expectPid(option, value, pid);
        for (const auto& words : std::to_array<std::vector<std::string>>({
                 {"name", "e", option, value, "--field", "pid"}, {"user", "alice", option, value, "--field", "pid"},
             })) {
            SCOPED_TRACE(testing::PrintToString(words));
            const auto args = parseCommand(words);
            ASSERT_TRUE(args);
            EXPECT_EQ(commandOutput(mockRootPath, *args), std::to_string(pid) + "\n");
        }
        for (auto words : std::to_array<std::vector<std::string>>({
                 {"summary"}, {"top", "--mem"}, {"top", "--sample", "1"}, {"top", "--io", "--sample", "1"},
             })) {
            words.insert(words.end(), {option, value, "-o", "ndjson"});
            SCOPED_TRACE(testing::PrintToString(words));
            const auto args = parseCommand(words);
            ASSERT_TRUE(args);
            const auto output = commandOutput(mockRootPath, *args);
            if (args->command == "summary") {
                EXPECT_TRUE(output.contains(R"("process_count": 1,)")) << output;
                EXPECT_TRUE(output.contains(std::format(R"("total_rss_kb": {},)", pid))) << output;
            } else {
                EXPECT_EQ(std::ranges::count(output, '\n'), 1) << output;
                EXPECT_TRUE(output.contains(std::format(R"("pid": {},)", pid))) << output;
            }
        }
    };
    // Two filters on the descriptors: one selects the first two processes, the other those with TCP.
    // The first process passes them with one descriptor, then with two different ones.
    for (const char* files : {R"(^socket:\[1000[12]\]$)", R"(server\.log$|\[10002\]$)"}) {
        const auto both = parseCommand({"list", "--open-file-regex", files, "--net-protocol", "tcp,tcp6", "--field", "pid"});
        ASSERT_TRUE(both);
        EXPECT_EQ(commandOutput(mockRootPath, *both), std::to_string(parentPid) + "\n") << files;
    }

    check("--local-port", "8080", parentPid);
    check("--remote-port", "53", workerPid);
    check("--local-addr", "0.0.0", parentPid);
    check("--local-addr-regex", "^::$", tcp6Pid);
    check("--local-addr", "ABCD:CDAB::100", udp6Pid);
    check("--local-addr", "abcd:cdab:0:0:0:0:100:1", udp6Pid);
    check("--remote-addr", "10.0.0", workerPid);
    check("--remote-addr", "ABCD:CD", udp6Pid);
    check("--remote-addr", "::FFFF:192", tcp6Pid);
    check("--remote-addr", "ABCD:CDAB:0:0:0:0:0200:2", udp6Pid);
    check("--remote-addr-regex", R"(^10\.)", workerPid);
    // Only the plain texts are converted to lowercase. [^A-Z] accepts these letters unless a pattern is converted too
    // or ignores case.
    check("--remote-addr-regex", "^[^A-Z]{4}:", udp6Pid);
    check("--local-addr-regex", "^[^A-Z]{4}:", udp6Pid);
    check("--net-protocol", "tcp", parentPid);
    check("--net-protocol", "udp", workerPid);
    check("--net-protocol", "tcp6", tcp6Pid);
    check("--net-protocol", "udp6", udp6Pid);
    check("--net-state", "listen", parentPid);
    check("--open-file", "socket:[10002]", workerPid);
    check("--open-file-regex", R"(^[^A-Z]ocket:\[10003\]$)", tcp6Pid);

    mockProc->buildProcess(500).withFd(3, "pipe:[10005]").create();
    for (const auto& [protocols, pids] : std::to_array<std::pair<const char*, const char*>>({
             {"tCp6,tcp,TCP", "100\n300\n"}, {"udp,UDP6", "200\n400\n"},
             {"UDP,tcp", "100\n200\n"}, {"udp6,TCP6", "300\n400\n"},
             {"tcp,udp,tcp6,udp6", "100\n200\n300\n400\n"},
         })) {
        SCOPED_TRACE(protocols);
        const auto list = parseCommand({"list", "--net-protocol", protocols, "--field", "pid"});
        ASSERT_TRUE(list);
        EXPECT_EQ(commandOutput(mockRootPath, *list), pids);
    }
    const auto summary = parseCommand({"summary", "--net-protocol=tcp,tcp6", "--net-state", "syn_sent", "-o", "json"});
    ASSERT_TRUE(summary);
    const auto report = commandOutput(mockRootPath, *summary);
    EXPECT_TRUE(report.contains(R"("process_count": 1,)")) << report;
    EXPECT_TRUE(report.contains(R"("total_rss_kb": 300,)")) << report;
}

std::string withoutReportTime(const std::string& line) {
    static const std::regex prefix(R"(^\{"report_time": "\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", )");
    std::smatch match;
    if (!std::regex_search(line, match, prefix)) {
        ADD_FAILURE() << line;
        return line;
    }
    return "{" + match.suffix().str();
}

TEST_F(CliCommandsTest, ConnectionFiltersRestrictTopAndSummary) {
    mockProc.createIo(workerPid, {});
    mockProc.createFdDir(workerPid, {{3, "socket:[10001]"}});
    mockProc.createSocketTable(workerPid, "tcp6",
        "header\n"
        "0: 00000000000000000000000000000000:1F90 00000000000000000000000000000000:0000 0A "
        "00000000:00000000 00:00000000 00000000 1000 0 10001\n");

    const auto check = [&](std::vector<std::string> command, std::string_view expected) {
        SCOPED_TRACE(testing::PrintToString(command));
        command.insert(command.end(), {"--local-port", "8080", "-o", "json"});
        const auto parsed = parseCommand(command);
        ASSERT_TRUE(parsed);
        args = *parsed;
        out.str("");
        err.str("");
        expectSuccess();
        const auto report = [&] { return args.command == "top" ? out.str() : withoutReportTime(out.str()); };
        EXPECT_EQ(report(), expected);

        out.str("");
        args.networkProtocol = "TCP";
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_TRUE(err.view().contains("--net-protocol TCP,TCP6")) << err.str();
        EXPECT_EQ(report(), args.command == "top" ? "[]\n" :
                  "{\"process_count\": 0, \"by_state\": {}, \"zombie_count\": 0, "
                  "\"total_threads\": 0, \"total_rss_kb\": 0, \"total_vm_kb\": 0}\n");
    };
    check({"top", "--sample", "1"}, "[{\"pid\": 200, \"cpu_percent\": 0, \"name\": \"worker\"}]\n");
    check({"top", "--io", "--sample", "1"},
          "[{\"pid\": 200, \"read_bytes_per_sec\": 0, \"write_bytes_per_sec\": 0, "
          "\"cpu_percent\": 0, \"name\": \"worker\"}]\n");
    check({"top", "--mem"}, "[{\"pid\": 200, \"rss_kb\": 300, \"name\": \"worker\"}]\n");
    check({"summary"}, "{\"process_count\": 1, \"by_state\": {\"R\": 1}, \"zombie_count\": 0, "
                       "\"total_threads\": 1, \"total_rss_kb\": 300, \"total_vm_kb\": 3000}\n");
}

TEST_F(CliCommandsTest, OpenFileFiltersMatchOneDescriptor) {
    mockProc.createFdDir(parentPid, {{0, "/mnt/backup/log"}, {3, "/tmp/log (deleted)"}});
    mockProc.createFdDir(workerPid, {{4, "/mnt/backup/log (deleted)"}});
    mockProc.buildProcess(300).withFd(0, "/mnt/backup/log (deleted)").create();
    const auto list = parseCommand({"list", "--open-file", "/mnt/backup", "--open-file-regex", R"(\(deleted\)$)",
                                    "--pid", "100,200", "--field", "pid"});
    ASSERT_TRUE(list);
    EXPECT_EQ(commandOutput(mockProc.getPath(), *list), "200\n");
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, ReportsCombineConnectionFilters) {
    // The process with the higher PID also uses more memory, so an order by memory would differ from the one by PID.
    for (const auto& [pid, inode, peer] : {
             std::tuple{parentPid, 10001, "00000000:0000 0A"}, {workerPid, 10002, "0100007F:01BB 01"},
         }) {
        mockProc.createIo(pid, {});
        mockProc.createFdDir(pid, {{3, std::format("socket:[{}]", inode)}});
        mockProc.createSocketTable(pid, "tcp", std::format(
            "header\n0: 0100007F:1F90 {} 00000000:00000000 00:00000000 00000000 1000 0 {}\n", peer, inode));
    }
    for (auto words : std::to_array<std::vector<std::string>>({
             {"summary"}, {"top", "--mem"}, {"top", "--sample", "1"}, {"top", "--io", "--sample", "1"},
         })) {
        SCOPED_TRACE(testing::PrintToString(words));
        const auto report = [&](std::initializer_list<std::string> filter) {
            words.insert(words.end(), filter);
            return commandOutput(mockProc.getPath(), parseCommand(words).value());
        };
        const auto both = report({"-o", "ndjson", "--local-port", "8080"});
        const auto one = report({"--remote-port", "443"});
        if (words.front() == "summary") {
            EXPECT_TRUE(both.contains(R"("process_count": 2,)")) << both;
            EXPECT_TRUE(one.contains(R"("process_count": 1,)")) << one;
        } else {
            EXPECT_EQ(std::ranges::count(both, '\n'), 2) << both;
            EXPECT_EQ(std::ranges::count(one, '\n'), 1) << one;
            EXPECT_TRUE(one.contains(R"("pid": 200,)")) << one;
        }
    }
}

TEST_F(CliCommandsTest, SystemNdjsonHoldsTheJsonObject) {
    populateSystemTree();
    args.command = "system";
    args.sampleDurationMs = 1;
    const auto report = [&](const char* format) {
        args.outputFormat = format;
        const auto text = commandOutput(mockProc.getPath(), args);
        return text.substr(text.find(',')); // After the report time.
    };
    // Only the line breaks and the indentation differ.
    auto json = std::regex_replace(report("json"), std::regex(",\n *"), ", ");
    json = std::regex_replace(json, std::regex("\n *"), "");
    EXPECT_TRUE(json.contains(R"("cpu_ticks": {"user": 100, )")) << json;
    EXPECT_EQ(report("ndjson"), json + '\n');
}

TEST_F(CommandLineFilterTest, EachStaticFilterSelectsItsProcess) {
    // The numbers of the two processes differ by one, so each limit has to be exact.
    mockProc->buildProcess(parentPid).withName("parent").withStat({.comm = "parent", .state = 'S'})
        .withExe("/opt/bin/manager").withStatusField("Uid", "3999999999\t3999999999\t3999999999\t3999999999")
        .withStatusField("VmRSS", "120 kB").withStatusField("VmSize", "1201 kB").create();
    mockProc->buildProcess(workerPid).withName("worker").withParent(parentPid)
        .withStat({.comm = "worker", .priority = 19}).withCwd("/srv/work")
        .withCmdline({"worker", "--batch"}).withStatusField("Uid", "42\t42\t42\t42")
        .withStatusField("VmRSS", "121 kB").withStatusField("VmSize", "1200 kB")
        .withStatusField("Threads", "2").create();

    struct FilterCase {
        const char* option;
        const char* value;
        int pid;
    };
    constexpr auto cases = std::to_array<FilterCase>({
        {.option = "--pid", .value = "100", .pid = parentPid},
        {.option = "--pid", .value = "100,999", .pid = parentPid},
        {.option = "--subtree", .value = "200", .pid = workerPid},
        {.option = "--name", .value = "worker", .pid = workerPid},
        {.option = "--uid", .value = "42", .pid = workerPid},
        {.option = "--ppid", .value = "100", .pid = workerPid},
        {.option = "--state", .value = "S", .pid = parentPid},
        {.option = "--state", .value = "S,T", .pid = parentPid},
        {.option = "--user", .value = "3999999999", .pid = parentPid},
        {.option = "--cmdline", .value = "batch", .pid = workerPid},
        {.option = "--exec-path", .value = "manager", .pid = parentPid},
        {.option = "--min-rss", .value = "121", .pid = workerPid},
        {.option = "--max-rss", .value = "120", .pid = parentPid},
        {.option = "--min-vm", .value = "1201", .pid = parentPid},
        {.option = "--max-vm", .value = "1200", .pid = workerPid},
        {.option = "--min-threads", .value = "2", .pid = workerPid},
        {.option = "--max-threads", .value = "1", .pid = parentPid},
        {.option = "--min-priority", .value = "20", .pid = parentPid},
        {.option = "--max-priority", .value = "19", .pid = workerPid},
        // [^A-Z] accepts no letter at all once a pattern ignores case.
        {.option = "--name-regex", .value = "^[^A-Z]orker$", .pid = workerPid},
        {.option = "--cmdline-regex", .value = "[^A-Z]atch$", .pid = workerPid},
        {.option = "--exec-path-regex", .value = "[^A-Z]anager$", .pid = parentPid},
        {.option = "--cwd", .value = "srv", .pid = workerPid},
        {.option = "--cwd-regex", .value = "[^A-Z]ork$", .pid = workerPid},
    });
    for (const auto& [option, value, pid] : cases) {
        SCOPED_TRACE(option);
        expectPid(option, value, pid);

        const bool isParent = pid == parentPid;
        const auto summary = parseCommand({"summary", option, value, "--output", "json"});
        ASSERT_TRUE(summary);
        EXPECT_EQ(withoutReportTime(commandOutput(mockRootPath, *summary)),
                  isParent ? "{\"process_count\": 1, \"by_state\": {\"S\": 1}, \"zombie_count\": 0, "
                             "\"total_threads\": 1, \"total_rss_kb\": 120, \"total_vm_kb\": 1201}\n"
                           : "{\"process_count\": 1, \"by_state\": {\"R\": 1}, \"zombie_count\": 0, "
                             "\"total_threads\": 2, \"total_rss_kb\": 121, \"total_vm_kb\": 1200}\n");

        const auto top = parseCommand({"top", "--mem", option, value, "--output", "json"});
        ASSERT_TRUE(top);
        EXPECT_EQ(commandOutput(mockRootPath, *top),
                  std::format(R"([{{"pid": {}, "rss_kb": {}, "name": "{}"}}])" "\n", pid, isParent ? 120 : 121,
                              isParent ? "parent" : "worker"));
        for (auto words : std::to_array<std::vector<std::string>>({{"top"}, {"top", "--io"}})) {
            words.insert(words.end(), {option, value, "--sample", "1", "-o", "ndjson"});
            const auto sampled = parseCommand(words);
            ASSERT_TRUE(sampled);
            const auto output = commandOutput(mockRootPath, *sampled);
            EXPECT_EQ(std::ranges::count(output, '\n'), 1) << output;
            EXPECT_TRUE(output.contains(std::format(R"("pid": {},)", pid))) << output;
        }
    }
}

TEST_F(CommandLineFilterTest, TextFiltersLeaveOutThisProgram) {
    constexpr int otherPid = 300;
    mockProc->buildProcess(parentPid).withName("worker").withCmdline({"worker", "--batch", "/data"})
        .withExe("/usr/bin/worker-analyzer").withCwd("/mnt/backup").create();
    mockProc->buildProcess(workerPid).withName("processAnalyzer")
        .withCmdline({"processAnalyzer", "list", "--cmdline", "batch"})
        .withExe("/usr/bin/processAnalyzer").withCwd("/mnt/backup").create();
    mockProc->buildProcess(otherPid).withName("backup").withCmdline({"backup", "/data"})
        .withExe("/usr/bin/backup").create();
    mockProc->createSymlinkAt("self", std::to_string(workerPid));

    expectPid("--cmdline", "batch", parentPid);
    expectPid("--cmdline-regex", "batch", parentPid);
    expectPid("--name", "er", parentPid);
    expectPid("--name-regex", "er$", parentPid);
    expectPid("--exec-path", "nalyzer", parentPid);
    expectPid("--exec-path-regex", "nalyzer$", parentPid);
    expectPid("--cwd", "/mnt", parentPid);
    expectPid("--cwd-regex", "backup$", parentPid);

    for (const int pid : {parentPid, workerPid}) {
        mockProc->createFdDir(pid, {{0, "pipe:[123]"}, {4, "/mnt/backup/log (deleted)"}});
    }
    expectPid("--open-file", "(deleted)", parentPid);
    expectPid("--open-file-regex", "^pipe:", parentPid);

    const auto byName = parseCommand({"name", "er", "--field", "pid"});
    ASSERT_TRUE(byName);
    EXPECT_EQ(commandOutput(mockRootPath, *byName), "100\n");

    // Searching only for this program's own name finds nothing.
    for (const auto& words : std::to_array<std::vector<std::string>>({
             {"list", "--name", "processAnalyzer", "--field", "pid"},
             {"name", "processAnalyzer", "--field", "pid"},
         })) {
        SCOPED_TRACE(testing::PrintToString(words));
        const auto selfOnly = parseCommand(words);
        ASSERT_TRUE(selfOnly);
        ProcessAnalyzer analyzer(mockRootPath);
        std::ostringstream out;
        const ScopedCoutBuf redirect(out.rdbuf());
        EXPECT_EQ(runCommand(*selfOnly, analyzer), ExitStatus::noMatch);
        EXPECT_EQ(out.str(), "");
    }

    // A listing without a text search still includes this program.
    const auto plainList = parseCommand({"list", "--field", "pid"});
    ASSERT_TRUE(plainList);
    EXPECT_EQ(commandOutput(mockRootPath, *plainList), "100\n200\n300\n");

    const auto byPid = parseCommand({"list", "--pid", std::to_string(workerPid), "--field", "pid"});
    ASSERT_TRUE(byPid);
    EXPECT_EQ(commandOutput(mockRootPath, *byPid), "200\n");

    mockProc->createFdDir(workerPid, {{3, "socket:[10001]"}});
    mockProc->createSocketTable(workerPid, "tcp",
        "header\n0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    expectPid("--local-addr", "0.0.0.0", workerPid);

    // All three command lines match. The name leaves out one process, the link `self` another.
    const auto both = parseCommand(
        {"name", "er", "--cmdline-regex", "batch|data", "--field", "pid"});
    ASSERT_TRUE(both);
    EXPECT_EQ(commandOutput(mockRootPath, *both), "100\n");
}

TEST_F(CommandLineFilterTest, SummaryCountsTheSelectedProcesses) {
    mockProc->buildProcess(parentPid).withName("parent").withStatusField("Threads", "2").create();
    mockProc->buildProcess(workerPid).withName("worker").withStatusField("Threads", "4").create();

    const auto args = parseCommand({"summary", "--name", "work", "-o", "json"});
    ASSERT_TRUE(args);
    const auto output = commandOutput(mockRootPath, *args);
    EXPECT_TRUE(withoutReportTime(output).starts_with("{\"process_count\": 1, ")) << output;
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

    const auto parsed = parseCommand({"list", "--state", "t"});
    ASSERT_TRUE(parsed);
    args = *parsed;
    args.singleField = "pid";
    expectSuccess();

    EXPECT_EQ(out.str(), "200\n");

    mockProc.buildProcess(300).create();
    const auto stopped = parseCommand({"list", "-s", "T,t,T", "--field", "pid"});
    ASSERT_TRUE(stopped);
    EXPECT_EQ(commandOutput(mockProc.getPath(), *stopped), "100\n200\n");

    const auto summary = parseCommand({"summary", "--state=t,r", "--pid", "100,200", "-o", "json"});
    ASSERT_TRUE(summary);
    const auto output = commandOutput(mockProc.getPath(), *summary);
    EXPECT_TRUE(output.contains(R"("by_state": {"t": 1})")) << output;
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, ListFieldWithAbsentPidIsEmpty) {
    args.pid = absentPid;
    args.singleField = "pid";

    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();
    EXPECT_TRUE(out.str().empty());

    mockProc.buildProcess(300).withName("worker").withParent(999).withStatusField("Uid", "100 100 100 100").create();
    for (const auto& command : std::to_array<std::vector<std::string>>({
             {"list"}, {"name", "work"}, {"user", "alice"}, {"summary"},
             {"top", "--mem"}, {"top", "--sample", "1"}, {"top", "--io", "--sample", "1"},
         })) {
        for (const auto* option : {"--pid=998,999", "--subtree=999"}) {
            auto words = command;
            words.insert(words.end(), {option, "-o", "json"});
            SCOPED_TRACE(testing::PrintToString(words));
            const auto parsed = parseCommand(words);
            ASSERT_TRUE(parsed);
            out.str("");
            EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::noMatch);
            EXPECT_TRUE(err.str().empty()) << err.str();
            if (words.front() == "summary") {
                EXPECT_TRUE(out.str().contains(R"("process_count": 0,)")) << out.str();
            } else {
                EXPECT_EQ(out.str(), "[]\n");
            }
        }
    }
}

TEST_F(CliCommandsTest, ListTree) {
    args.selectedColumns.clear();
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

TEST_F(CliCommandsTest, EmptyListingNamesTheLikelyReason) {
    args.singleField = "pid";
    args.filtered = true;
    const auto note = [&](int expectedStatus = ExitStatus::noMatch) {
        out.str("");
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), expectedStatus);
        return err.str();
    };
    args.user = "alice";
    EXPECT_EQ(note(), "");
    args.user = "no such account";
    for (const auto* command : {"summary", "top", "list"}) {
        args.command = command;
        EXPECT_TRUE(note().contains("no account named 'no such account'")) << command << err.str();
    }
    args.user.reset();

    args.name = "fifteen-letters";
    EXPECT_EQ(note(), "");
    args.name = "sixteen-letters!";
    for (const auto* command : {"name", "list", "summary", "top"}) {
        SCOPED_TRACE(command);
        args.command = command;
        EXPECT_TRUE(note().contains("15 bytes")) << command << err.str();
    }
    args.command = "top";
    args.topByMem = true;
    args.outputFormat = "json";
    EXPECT_TRUE(note().contains("15 bytes")) << err.str();
    EXPECT_EQ(out.str(), "[]\n");
    args.topByMem = false;
    args.topByIo = true;
    EXPECT_TRUE(note().contains("15 bytes")) << err.str();
    EXPECT_EQ(out.str(), "[]\n");
    args.topByIo = false;
    args.command = "summary";
    EXPECT_TRUE(note().contains("15 bytes")) << err.str();
    EXPECT_TRUE(withoutReportTime(out.str()).starts_with("{\"process_count\": 0, ")) << out.str();
    args.outputFormat.reset();
    args.command = "list";
    // The kernel gives its own threads longer names.
    mockProc.buildProcess(workerPid).withName("kworker/u64:1-events_unbound").create();
    args.name = "u64:1-events_unbound";
    EXPECT_EQ(note(ExitStatus::ok), "");
    EXPECT_EQ(out.str(), "200\n");

    args.name.reset();
    args.cmdlineFilter = "--brief";
    EXPECT_EQ(note(), "Note: '--brief' was taken as the text of --cmdline.\n");
    args.cmdlineFilter = "--config";
    EXPECT_EQ(note(), "");
    mockProc.buildProcess(workerPid).withName("worker").withCmdline({"worker", "--brief"}).create();
    args.cmdlineFilter = "--brief";
    EXPECT_EQ(note(ExitStatus::ok), "");
    EXPECT_EQ(out.str(), "200\n");
    mockProc.buildProcess(workerPid).withName("worker").create();
    args.cmdlineFilter.reset();

    for (const auto& [option, member, value] : std::to_array<std::tuple<const char*, std::optional<std::string> ParsedArguments::*, const char*>>({
             {"--name", &ParsedArguments::name, "--brief"},
             {"--user", &ParsedArguments::user, "--watch"},
             {"--cmdline", &ParsedArguments::cmdlineFilter, "-b"},
             {"--exec-path", &ParsedArguments::executablePathFilter, "--output"},
             {"--name-regex", &ParsedArguments::nameRegexPattern, "--user=root"},
             {"--cmdline-regex", &ParsedArguments::cmdlineRegexPattern, "--help"},
             {"--exec-path-regex", &ParsedArguments::executablePathRegexPattern, "-s"},
             {"--cwd", &ParsedArguments::cwdFilter, "--brief"},
             {"--cwd-regex", &ParsedArguments::cwdRegexPattern, "--help"},
             {"--open-file", &ParsedArguments::openFileFilter, "--brief"},
             {"--open-file-regex", &ParsedArguments::openFileRegexPattern, "--help"},
             {"--local-addr", &ParsedArguments::networkLocalAddrFilter, "--brief"},
             {"--local-addr-regex", &ParsedArguments::networkLocalAddrRegexPattern, "--watch"},
             {"--remote-addr", &ParsedArguments::networkRemoteAddrFilter, "--brief"},
             {"--remote-addr-regex", &ParsedArguments::networkRemoteAddrRegexPattern, "--watch"},
         })) {
        SCOPED_TRACE(option);
        args.*member = value;
        const auto notes = note();
        EXPECT_TRUE(notes.contains(std::format("Note: '{}' was taken as the text of {}.\n", value, option))) << notes;
        EXPECT_EQ(notes.find("was taken"), notes.rfind("was taken")) << notes; // -u is another name of --user
        (args.*member).reset();
    }
    for (const auto& [member, value, expected] : std::to_array<std::tuple<std::optional<std::string> ParsedArguments::*, const char*, const char*>>({
             {&ParsedArguments::name, "nginx|sshd", "Note: 'nginx|sshd' was taken as plain text, which matches anywhere without wildcards. "
              "Use --name-regex for a regular expression.\n"},
             {&ParsedArguments::cmdlineFilter, "^ssh", "Use --cmdline-regex for a regular expression.\n"},
             {&ParsedArguments::executablePathFilter, "/bin/py*", "Use --exec-path-regex for a regular expression.\n"},
             {&ParsedArguments::cwdFilter, "log$", "Use --cwd-regex for a regular expression.\n"},
             {&ParsedArguments::openFileFilter, R"(\.log)", "Use --open-file-regex for a regular expression.\n"},
             {&ParsedArguments::networkLocalAddrFilter, "0.0.0.0:80",
              "Note: --local-addr looks for the text in numeric addresses such as 10.0.0.5 or fe80::1. "
              "Use --local-addr-regex for a regular expression and --local-port for a port.\n"},
             {&ParsedArguments::networkLocalAddrFilter, "10.0.0.5:*", "and --local-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "10.*", "Use --remote-addr-regex for a regular expression and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "example.org", "and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "10.0.0.0/8", "and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, ":65535", "and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "[::1]", "and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "::ffff:10.0.0.5:443", "and --remote-port for a port.\n"},
             {&ParsedArguments::networkRemoteAddrFilter, "::ffff:10.0.0.5", ""},
             {&ParsedArguments::networkRemoteAddrFilter, "fe80::1:443", ""},
             {&ParsedArguments::networkRemoteAddrFilter, "2001:4860", ""},
             {&ParsedArguments::networkRemoteAddrFilter, "FE80::1", ""},
             {&ParsedArguments::networkRemoteAddrFilter, ":ffff", ""},
             {&ParsedArguments::cmdlineFilter, "[10.0.0.5]:443", ""},
             {&ParsedArguments::cmdlineFilter, "org.example.Outer$Inner", ""},
             {&ParsedArguments::cmdlineFilter, R"(C:\tools\a^b.exe)", ""},
             {&ParsedArguments::nameRegexPattern, "^none$", ""},
             {&ParsedArguments::user, "a|b", ""},
         })) {
        SCOPED_TRACE(value);
        args.*member = value;
        const auto notes = note();
        EXPECT_TRUE(notes.contains(expected)) << notes;
        EXPECT_EQ(notes.contains("Use --"), *expected != '\0') << notes;
        (args.*member).reset();
    }
    args.command = "name"; // needs a plain text itself
    args.name = "nginx*";
    EXPECT_TRUE(note().contains("Use list --brief --name-regex for a regular expression.\n")) << err.str();
    args.command = "list";
    args.name.reset();

    args.cwdRegexPattern = ".*";
    EXPECT_EQ(note(), "");
    mockProc.createSymlinkAt("200/cwd", "/mnt/backup");
    args.cwdFilter = "/mnt";
    args.name = "worker";
    EXPECT_EQ(note(ExitStatus::ok), "");
    EXPECT_EQ(out.str(), "200\n");
    args.name = "parent";
    EXPECT_EQ(note(), "");
    args.name.reset();
    args.cwdFilter.reset();
    args.cwdRegexPattern.reset();

    args.networkLocalPort = 1;
    mockProc.createSymlinkAt("200/exe", "/bin/worker");
    EXPECT_EQ(note(), "");
    if (::geteuid() == 0) return; // Root can read a locked folder.
    mockProc.buildProcess(workerPid + 1).withName("worker").create();
    for (const auto* folder : {"200/fd", "201/fd"}) {
        mockProc.createDirectoryAt(folder);
        fs::permissions(analyzer.getProcPath() / folder, fs::perms::none);
    }
    for (const auto* command : {"top", "summary", "list"}) {
        SCOPED_TRACE(command);
        const auto parsed = parseCommand({command, "--local-port", "1"});
        ASSERT_TRUE(parsed);
        args = *parsed;
        EXPECT_TRUE(note().contains("CAP_DAC_READ_SEARCH")) << err.str();
        EXPECT_EQ(std::ranges::count(err.str(), '\n'), 1) << err.str();
    }
    args.executablePathFilter = "/bin/worker";
    EXPECT_TRUE(note().contains("CAP_DAC_READ_SEARCH")) << err.str();
    args.name = "parent";
    EXPECT_EQ(note(), "");
    args.name.reset();
    args.executablePathFilter = "/no such program";
    EXPECT_EQ(note(), "");
    args.networkLocalPort.reset();
    EXPECT_EQ(note(), "");

    for (const auto* option : {"--open-file", "--open-file-regex"}) {
        const auto parsed = parseCommand({"list", option, "/data"});
        ASSERT_TRUE(parsed);
        args = *parsed;
        EXPECT_TRUE(note().contains("some processes were skipped")) << err.str();
        EXPECT_TRUE(err.str().contains("CAP_DAC_READ_SEARCH")) << err.str();
        for (const auto& [path, match] : {
                 std::pair{&ParsedArguments::cwdFilter, "/mnt"}, {&ParsedArguments::cwdRegexPattern, "backup$"},
                 {&ParsedArguments::executablePathRegexPattern, "worker$"},
             }) {
            args.*path = match;
            EXPECT_TRUE(note().contains("CAP_DAC_READ_SEARCH")) << match;
            args.*path = "/nowhere";
            EXPECT_EQ(note(), "");
            (args.*path).reset();
        }
    }
}

TEST_F(CliCommandsTest, EmptySearchTriesNoPatternOnAnotherProgram) {
    mockProc.createCmdline(workerPid, {"java", std::string(40000, 'x')}); // The pattern takes many seconds for this text.
    mockProc.createSymlinkAt("200/exe", "/bin/worker");
    mockProc.createSymlinkAt("200/cwd", "/srv/work");
    for (auto words : std::to_array<std::vector<std::string>>({
             {"--exec-path", "/nowhere"}, {"--exec-path-regex", "/nowhere", "--local-port", "1"},
             {"--cwd", "/nowhere"}, {"--cwd-regex", "/nowhere", "--open-file", "/data"}})) {
        words.insert(words.begin(), {"list", "--cmdline-regex", "java.*(?!.*debug)"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        const auto start = std::chrono::steady_clock::now();
        EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::noMatch);
        ASSERT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5)) << words[3];
    }
}

TEST_F(CliCommandsTest, SearchForAStateThatNoProcessHasSaysSo) {
    mockProc.createDirectoryAt("200/fd");
    fs::permissions(analyzer.getProcPath() / "200/fd", fs::perms::none); // Root can read a locked folder.
    const std::string locked = ::geteuid() == 0 ? "" : "Note: some processes were skipped. Reading these details needs root "
                                                       "(CAP_SYS_PTRACE, for descriptors also CAP_DAC_READ_SEARCH).\n";
    const auto noteOf = [&](const char* command, const char* protocol, const char* state, const char* format) {
        const auto parsed = parseCommand({command, "--net-protocol", protocol, "--net-state", state, "--output", format});
        out.str("");
        err.str("");
        EXPECT_EQ(parsed ? runCommand(*parsed, analyzer) : ExitStatus::usage, ExitStatus::noMatch);
        return err.str();
    };
    for (const auto& [protocol, state, expected] : std::to_array<std::tuple<const char*, const char*, std::string>>({
             {"udp", "listen", "Note: a UDP socket is never LISTEN. Look for one that waits for data with --net-state UNCONN.\n"},
             {"udp,udp6", "time_wait", "Note: a UDP socket is never TIME_WAIT. Look for one that waits for data with --net-state UNCONN.\n"},
             {"udp", "close", "Note: a UDP socket is never CLOSE. Look for one that waits for data with --net-state UNCONN.\n"},
             {"tcp6", "unconn", "Note: a TCP socket is never UNCONN. Look for one that waits for connections with --net-state LISTEN.\n"},
             {"tcp", "time_wait", "Note: a connection in TIME_WAIT no longer belongs to a process.\n"},
             {"tcp,udp", "time_wait", "Note: a connection in TIME_WAIT no longer belongs to a process.\n"},
             {"tcp,udp", "close", "Note: the kernel does not list closed TCP sockets.\n"},
             {"tcp,udp", "listen", locked},
             {"tcp,udp", "unconn", locked},
             {"tcp", "listen", locked},
             {"udp6", "unconn", locked},
             {"udp6", "established", locked},
             {"udp6", "unknown", locked},
         })) {
        EXPECT_EQ(noteOf("list", protocol, state, "table"), expected) << protocol << ' ' << state;
    }
    noteOf("summary", "udp", "listen", "json");
    EXPECT_TRUE(out.view().contains(R"("socket_found": false)")) << out.str();

    // The table counts, not what Linux does today.
    mockProc.createFileAt("self/net/tcp", "header\n0: 00000000:1F90 00000000:0000 06 00000000:00000000 00:00000000 00000000 0 0 4711\n");
    EXPECT_EQ(noteOf("list", "tcp", "time_wait", "table"),
              "Note: a socket matches, but this search found no process that holds it.\n" + locked);
}

TEST_F(CliCommandsTest, EmptyListingTellsThatASocketMatches) {
    const auto noteForInode = [&](const std::string& inode, const std::vector<std::string>& command) {
        const std::string rest = " 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 ";
        mockProc.createFileAt("self/net/tcp", "header\n0: 00000000:1F90" + rest + inode +
                                              "\n1: 00000000:0050" + rest + "4712\n");
        const auto parsed = parseCommand(command);
        EXPECT_TRUE(parsed);
        err.str("");
        EXPECT_EQ(runCommand(parsed.value(), analyzer), ExitStatus::noMatch);
        return err.str();
    };
    const std::string note = "Note: a socket matches, but this search found no process that holds it.\n";
    for (const auto* command : {"list", "summary", "top"}) {
        SCOPED_TRACE(command);
        EXPECT_EQ(noteForInode("4711", {command, "--local-port", "8080"}), note);
        EXPECT_EQ(noteForInode("4711", {command, "--local-port", "8081"}), "");
        EXPECT_EQ(noteForInode("0", {command, "--local-port", "8080"}), ""); // closed, or not accepted yet
    }

    mockProc.createFdDir(parentPid, {{3, "socket:[4711]"}});
    mockProc.createSymlinkAt("100/net/tcp", "../../self/net/tcp");
    EXPECT_EQ(noteForInode("4711", {"list", "--local-port", "8080", "--name", "worker"}), note);
    EXPECT_EQ(runCommand(parseCommand({"list", "--local-port", "8080"}).value(), analyzer), ExitStatus::ok);
}

// Port 8080 with the inode 4711.
constexpr const char* listenerTable =
    "header\n0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 0 0 4711\n";

TEST_F(CliCommandsTest, SummaryJsonTellsThatASocketMatches) {
    const auto check = [&](const std::string& port, std::string_view end, int status = ExitStatus::noMatch,
                           std::initializer_list<std::string> more = {}) {
        for (auto words : std::to_array<std::vector<std::string>>({
                 {"json"}, {"ndjson"}, {"ndjson", "--watch", "1", "--iterations", "1"}})) {
            words.insert(words.begin(), {"summary", "--local-port", port, "--output"});
            words.insert(words.end(), more);
            const auto parsed = parseCommand(words);
            ASSERT_TRUE(parsed);
            out.str("");
            EXPECT_EQ(runCommand(*parsed, analyzer), status);
            EXPECT_TRUE(out.str().ends_with(end)) << out.str();
        }
    };
    check("8080", R"("total_vm_kb": 0})" "\n", ExitStatus::noMatch, {"--net-state", "close"}); // No table, so nobody knows.
    mockProc.createFileAt("self/net/tcp", listenerTable);
    check("8080", R"("total_vm_kb": 0, "socket_found": true})" "\n");
    check("8081", R"("total_vm_kb": 0})" "\n"); // The UDP table is missing.
    mockProc.createFileAt("self/net/udp", "header\n");
    check("8081", R"("total_vm_kb": 0, "socket_found": false})" "\n");
    check("8080", R"("socket_found": false})" "\n", ExitStatus::noMatch, {"--net-state", "established"});

    mockProc.createFdDir(parentPid, {{3, "socket:[4711]"}});
    mockProc.createFileAt("100/net/tcp", listenerTable);
    check("8080", R"("total_vm_kb": 1200, "socket_found": true})" "\n", ExitStatus::ok);
    mockProc.createFileAt("self/net/tcp", "header\n"); // The process listens in another network.
    check("8080", R"("total_vm_kb": 1200, "socket_found": false})" "\n", ExitStatus::ok);
}

TEST_F(CliCommandsTest, SummaryLooksAtTheSocketsOnce) {
    mockProc.createFileAt("self/net/tcp", listenerTable);
    mockProc.createFileAt("self/net/udp", "header\n");
    const auto parsed = parseCommand({"summary", "--local-port", "8080", "--output", "json"});
    ASSERT_TRUE(parsed);
    bool once = false;
    // Another program can open the table as well.
    for (int attempts = 5; !once && attempts > 0; --attempts) {
        const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
        if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
        ASSERT_GE(::inotify_add_watch(events.get(), (analyzer.getProcPath() / "self/net/tcp").c_str(),
                                      IN_OPEN | IN_CLOSE_NOWRITE), 0);
        EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::noMatch);
        std::array<inotify_event, 4> seen{};
        once = ::read(events.get(), seen.data(), sizeof(seen)) == 2 * sizeof(inotify_event);
    }
    EXPECT_TRUE(once) << "The note and the JSON report can contradict each other";
    EXPECT_TRUE(out.str().contains(R"("socket_found": true)")) << out.str();
    EXPECT_TRUE(err.str().contains("a socket matches")) << err.str();
}

TEST_F(CliCommandsTest, EmptyListingNamesSkippedProcesses) {
    char firstLetter = 0;
    if (::readlink("/proc/1/exe", &firstLetter, 1) >= 0 || errno != EACCES) {
        GTEST_SKIP() << "Process 1 can be inspected";
    }
    ProcessAnalyzer live;
    const auto expectNote = [&](int pid, bool expected) {
        err.str("");
        args.pid = pid;
        EXPECT_EQ(runCommand(args, live), ExitStatus::noMatch);
        EXPECT_EQ(err.str().contains("some processes were skipped"), expected) << err.str();
    };
    args.networkLocalPort = 1;
    expectNote(1, true);
    expectNote(::getpid(), false);
    args.command = "summary";
    args.outputFormat = "json";
    expectNote(1, true);
    EXPECT_TRUE(out.str().contains(R"("socket_found": )")) << out.str();
    args.outputFormat.reset();
    args.networkLocalPort.reset();
    args.executablePathFilter = "/no such program";
    for (const auto* command : {"list", "summary", "top"}) {
        SCOPED_TRACE(command);
        args.command = command;
        args.topByMem = (args.command == "top");
        expectNote(1, true);
    }
    args.command = "list";
    args.topByMem = false;
    args.executablePathFilter.reset();
    args.executablePathRegexPattern = "^no such program";
    expectNote(1, true);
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
    EXPECT_EQ(out.str(), "[{\"pid\": 300, \"rss_kb\": 400, \"name\": \"NGINX\"}]\n");
}

TEST_F(RegexFilterTest, PreservesSearchMatches) {
    constexpr std::array cases{
        std::pair{"^worker", true},
        std::pair{"^--flag", false},
        std::pair{"abab$", true},
        std::pair{"worker$", false},
        std::pair{"^missing|--flag", true},
        std::pair{"^missing|absent$", false},
        std::pair{"^(missing|abab)", false}, // This bar ends no alternative.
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
        EXPECT_EQ(runCommand(args, analyzer), matches ? ExitStatus::ok : ExitStatus::noMatch);
        EXPECT_TRUE(err.str().empty()) << err.str();
        EXPECT_EQ(out.str(), matches ? "200\n" : "");
    }
}

TEST_F(RegexFilterTest, RejectsPatternThatOnlyCompilesWithWrapper) {
    EXPECT_FALSE(parseCommand({"list", "--cmdline-regex", "a)(b"}));
    EXPECT_EQ(err.str(), "Error: invalid regex for --cmdline-regex 'a)(b'.\n");
}

TEST_F(RegexFilterTest, SearchesOnlyProcessesThatPassTheOtherFilters) {
    // The pattern would take minutes on the command line of the parent.
    constexpr std::size_t textLength = 100'000;
    constexpr rlimit cpuSeconds{.rlim_cur = 10, .rlim_max = 10};
    constexpr int otherWorkerPid = 201;
    mockProc.createCmdline(parentPid, {std::string(textLength, 'x')});
    mockProc.createCmdline(workerPid, {"worker --flag"});
    mockProc.buildProcess(otherWorkerPid).withName("worker").withCmdline({"worker", "--debug"}).create();
    args.cmdlineRegexPattern = "(?=.*absent)|flag";
    args.singleField = "pid";

    const auto expectWorker = [&] {
        EXPECT_EXIT({
            ::setrlimit(RLIMIT_CPU, &cpuSeconds);
            ::_exit(runCommand(args, analyzer) == 0 && out.str() == "200\n" ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    };
    args.ppidFilter = parentPid;
    expectWorker();

    args.ppidFilter.reset();
    args.pids = {workerPid, otherWorkerPid};
    expectWorker();

    args.pids.clear();
    args.command = "name";
    args.name = "WORK";
    expectWorker();
}

TEST_F(RegexFilterTest, SearchesLongTextsInTime) {
    constexpr std::size_t textLength = 100'000;
    // A backtracking matcher would need minutes for the first pattern and never end on the second.
    constexpr rlimit cpuSeconds{.rlim_cur = 10, .rlim_max = 10};
    args.pid = workerPid;
    args.singleField = "pid";
    const auto expectInTime = [&](const std::string& pattern, const std::string& text, const std::string& expected) {
        mockProc.createCmdline(workerPid, {text});
        args.cmdlineRegexPattern = pattern;
        const int expectedStatus = expected.empty() ? ExitStatus::noMatch : ExitStatus::ok;
        EXPECT_EXIT({
            ::setrlimit(RLIMIT_CPU, &cpuSeconds);
            ::_exit(runCommand(args, analyzer) == expectedStatus && out.str() == expected ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    };

    for (const auto& [pattern, fill, expected] : {
             std::tuple{"x.*y", 'x', ""},
             std::tuple{"(a+)+$", 'a', ""},
             std::tuple{R"(\S+(?=\.war ))", 'x', ""},
             std::tuple{R"([^/]+(?=\.war ))", 'x', ""},
             std::tuple{"(?=.*!)(?=.*x)", 'x', "200\n"},
             std::tuple{"(?=.*x).*!", 'x', "200\n"},
             std::tuple{"(?=x+!).*!", 'x', "200\n"},
             std::tuple{"(?=x{2,}!).*!", 'x', "200\n"},
             std::tuple{"(?=(x|y).*!).*!", 'x', "200\n"},
             std::tuple{"(?=(?!z).*!).*!", 'x', "200\n"},
             std::tuple{"(?!-)(?!.*absent).*!", 'x', "200\n"},
             std::tuple{"(?!-)x+y", 'x', ""},
             std::tuple{"(?=x)x+y", 'x', ""},
             std::tuple{R"(x+y\b)", 'x', ""},
             std::tuple{"x(?!.*absent)", 'x', "200\n"},
             std::tuple{"x(?!.*absent).*!", 'x', "200\n"},
             std::tuple{"(?!-)(?:x|y)x(?!.*absent).*!", 'x', "200\n"},
             std::tuple{"x(?=.*!).*!", 'x', "200\n"},
             std::tuple{"x(?!(?:y|z)/).*y", 'x', ""},
             // Each alternative is searched in the way that suits it.
             std::tuple{"y(?!.*absent)|x+y", 'x', ""},
             std::tuple{"y(?!.*absent).*z|x+y", 'x', ""},
             std::tuple{R"(\||x+y|y(?!.*absent))", 'x', ""},
             std::tuple{"x+z|x(?!.*absent).*!", 'x', "200\n"},
             // None of these has a lookahead.
             std::tuple{"[(?=x]+y", 'x', ""},
             std::tuple{R"([\](?=x]+y)", 'x', ""},
             std::tuple{R"([\c](?=x]+y)", 'x', ""},
             std::tuple{"[[:alpha:](?=]+y", 'x', ""},
             std::tuple{"[[.a.](?=x]+y", 'x', ""},
             std::tuple{"[[=a=](?=x]+y", 'x', ""},
             std::tuple{R"(\(?=?x+y)", 'x', ""},
             std::tuple{R"(\c(?=?x+y)", 'x', ""},
         }) {
        SCOPED_TRACE(pattern);
        expectInTime(pattern, std::string(textLength, fill) + '!', expected);
    }

    // Behind a repetition, a lookahead runs at every position. One pass does that only once.
    constexpr std::size_t shortLength = 1'500;
    for (const auto* pattern : {"x+(?=.*!)y", "x*(?=.*!)y", "x{2,}(?=.*!)y"}) {
        SCOPED_TRACE(pattern);
        expectInTime(pattern, std::string(shortLength, 'x') + '!', "");
    }
}

TEST_F(RegexFilterTest, PathAndAddressRegexesUsePolynomialMatcher) {
    constexpr std::size_t pathLength = 40;
    const std::string path = '/' + std::string(pathLength, 'f');
    for (const auto* link : {"200/exe", "200/cwd"}) mockProc.createSymlinkAt(link, path);
    mockProc.createFdDir(workerPid, {{3, "socket:[10001]"}, {4, path}});
    mockProc.createSocketTable(workerPid, "tcp6",
        "header\n"
        "0: FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF:1F90 FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF:0050 01 "
        "00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    constexpr itimerval cpuLimit{.it_interval = {}, .it_value = {.tv_sec = 0, .tv_usec = 300'000}};
    for (const auto* option : {"--exec-path-regex", "--cwd-regex", "--open-file-regex",
                               "--local-addr-regex", "--remote-addr-regex"}) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"list", option, "([0-9a-f:]+)+!", "--field", "pid"});
        ASSERT_TRUE(parsed);
        EXPECT_EXIT({
            ::setitimer(ITIMER_VIRTUAL, &cpuLimit, nullptr);
            ::_exit(runCommand(*parsed, analyzer) == ExitStatus::noMatch && out.str().empty() ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
}

TEST_F(CliCommandsTest, EmptySearchForIpv4NamesAMatchingIpv6Socket) {
    const std::string anyAddress(32, '0');
    const auto table = [&](const char* state, const char* inode) {
        return std::format("header\n0: {0}:1F90 {0}:0000 {1} 00000000:00000000 00:00000000 00000000 1000 0 {2}\n", anyAddress, state, inode);
    };
    mockProc.buildProcess(workerPid).withName("server").withFd(3, "socket:[10001]").withFd(4, "socket:[10002]").create();
    mockProc.createSocketTable(workerPid, "tcp6", table("0A", "10001"));
    mockProc.createSocketTable(workerPid, "udp6", table("07", "10002"));
    args.singleField = "pid";

    for (const auto& [name, protocol, state, advice] : std::to_array<std::array<const char*, 4>>({
             {"server", "TCP", "LISTEN", "--net-protocol TCP,TCP6"},
             {"server", "UDP", "UNCONN", "--net-protocol UDP,UDP6"},
             {"server", "TCP,UDP", "LISTEN", ""},
             {"server", "UDP", "LISTEN", "a UDP socket is never LISTEN"},
             {"server", "TCP6", "UNCONN", "a TCP socket is never UNCONN"},
             {"parent", "TCP", "LISTEN", ""},
         })) {
        args.name = name;
        args.networkProtocol = protocol;
        args.networkState = state;
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_EQ(out.str(), "") << protocol << state;
        EXPECT_EQ(std::ranges::count(err.str(), '\n'), *advice == '\0' ? 0 : 1) << protocol << state << err.str();
        EXPECT_TRUE(err.str().contains(advice)) << protocol << state << err.str();
    }

    args.name.reset();
    args.states = {'S', 'D'};
    args.networkProtocol = "TCP";
    args.networkState = "LISTEN";
    err.str("");
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();

    args.states.clear();
    mockProc.buildProcess(300).create();
    args.subtreePid = 300;
    err.str("");
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();

    args.subtreePid.reset();
    args.pids = {parentPid, absentPid};
    err.str("");
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();
}

TEST_F(CliCommandsTest, UserListsProcesses) {
    constexpr uint32_t otherUid = 300;
    mockProc.buildProcess(1).withName("init").withStatusField("Uid", "300 300 300 300").create();
    mockProc.createStatus(parentPid, {{"Uid", "100 100 100 100"}});
    mockProc.createStatus(workerPid, {{"Uid", "100 100 100 100"}});
    args.command = "user";
    args.singleField = "pid";
    const auto pids = [&](const char* user, std::optional<uint32_t> uid, int expectedStatus = ExitStatus::ok) {
        args.user = user;
        args.uidFilter = uid;
        out.str("");
        EXPECT_EQ(runCommand(args, analyzer), expectedStatus);
        EXPECT_TRUE(err.str().empty()) << err.str();
        return out.str();
    };
    for (const auto* user : {"alice", "backup", "300", "100", "0100"}) {
        EXPECT_EQ(pids(user, std::nullopt), "100\n200\n") << user;
        EXPECT_EQ(pids(user, 100), "100\n200\n") << user;
    }
    for (const auto* user : {"alice", "100"}) {
        EXPECT_EQ(pids(user, otherUid, ExitStatus::noMatch), "") << user;
    }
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
    EXPECT_TRUE(output().starts_with("PID      NAME\n")) << out.str();
    args.selectedColumns.clear();
    args.singleField = "name";
    EXPECT_EQ(output(), "worker\n");
    args.singleField.reset();
    args.outputFormat = "csv";
    EXPECT_EQ(output(), "pid,user,name,state,rss_kb\n200,N/A,worker,R,300\n");
    for (const char* format : {"table", "json", "ndjson", "tree"}) {
        args.outputFormat = format;
        args.command = "list";
        args.briefMode = true;
        const auto listed = output();
        args.briefMode = false;
        for (const char* command : {"show", "pid"}) {
            SCOPED_TRACE(std::format("{} {}", command, format));
            args.command = command;
            EXPECT_EQ(output(), listed);
        }
    }
}

TEST_F(CliCommandsTest, OnlyListWithoutBriefPrintsAllDefaultColumns) {
    args.selectedColumns.clear();
    const auto expectColumns = [&](bool all) {
        args.outputFormat = "csv";
        out.str("");
        expectSuccess();
        EXPECT_EQ(out.str().substr(0, out.str().find('\n')),
                  all ? "pid,user,name,state,rss_kb,vm_kb,threads,cmdline" : "pid,user,name,state,rss_kb");
        for (const char* format : {"table", "json", "ndjson"}) {
            args.outputFormat = format;
            out.str("");
            expectSuccess();
            EXPECT_EQ(out.str().contains(args.outputFormat == "table" ? "CMDLINE" : "\"cmdline\": "), all) << out.str();
        }
    };
    expectColumns(/*all=*/true);
    args.briefMode = true;
    expectColumns(/*all=*/false);
    args.briefMode = false;
    args.pid = workerPid;
    for (const char* command : {"name", "user", "show", "pid"}) {
        SCOPED_TRACE(command);
        args.command = command;
        expectColumns(/*all=*/false);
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

TEST_F(CliCommandsTest, LeavesOutCpusThatThisMachineDoesNotHave) {
    const ChildProcess child;
    mockProc.buildProcess(child.pid()).withStatusField("Cpus_allowed_list", "0-8191").create();
    args.command = "show";
    args.pid = child.pid();
    args.selectedColumns.clear();
    args.showAffinity = true;
    expectSuccess(); // This proc tree could come from another machine.
    EXPECT_TRUE(out.str().ends_with(", 8190, 8191\n")) << out.str();

    cpu_set_t mask;
    ASSERT_EQ(::sched_getaffinity(child.pid(), sizeof(mask), &mask), 0);
    int cpu = CPU_SETSIZE - 1;
    while (CPU_ISSET(static_cast<size_t>(cpu), &mask) == 0) --cpu;
    mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{}\n", ::getpid()));
    args.command = "affinity";
    args.affinityCpus = std::vector{cpu};
    out.str("");
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with(std::format(" to {}.\n", cpu))) << out.str();
    args.command = "show";
    out.str("");
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with(std::format("\nCPU Affinity:\n  {}\n", cpu))) << out.str();

    // The list in the proc tree is also printed when the kernel does not answer.
    mockProc.buildProcess(absentPid).withStatusField("Cpus_allowed_list", "3,5").create();
    args.pid = absentPid;
    out.str("");
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("\nCPU Affinity:\n  3, 5\n")) << out.str();
}

TEST_F(CliCommandsTest, ShowPrintsAffinityAfterEnvironmentError) {
    mockProc.createStatus(workerPid, {{"Cpus_allowed_list", "1,3"}});
    const auto parsed = parseCommand(
        {"show", "--pid", std::to_string(workerPid), "--env", "--affinity"});
    ASSERT_TRUE(parsed);

    EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::error);
    EXPECT_EQ(err.str(), "Error reading environment of process 200: File or directory not found\n");
    EXPECT_TRUE(out.str().ends_with("\n\nCPU Affinity:\n  1, 3\n")) << out.str();
}

TEST_F(CliCommandsTest, ShowPrintsDetailsAndChildren) {
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showChildren = true;
    mockProc.createStat(300, {.pid = 300, .comm = "grandchild", .ppid = workerPid});

    expectSuccess();

    const std::string output = out.str();
    EXPECT_TRUE(output.starts_with("PID:"));
    EXPECT_NE(output.find("parent\n"), std::string::npos);
    EXPECT_TRUE(std::regex_search(output, std::regex("\nChildren:\nPID .*\n-.*\n200 .* worker .*\n$"))) << output;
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
    const auto expectMissing = [&] {
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_TRUE(out.str().empty());
        EXPECT_EQ(err.str(), std::format("Error: no process with PID {}.\n", absentPid));
    };
    expectMissing();
    mockProc.createDirectoryAt(std::to_string(absentPid)); // The process ends just after its folder was opened.
    err.str("");
    expectMissing();
    // The library keeps its own error text.
    EXPECT_EQ(analyzer.getProcessDetails(absentPid).error().message(), "Analyzer: Process not found");
}

TEST_F(CliCommandsTest, ShowMalformedStatExitsWithError) {
    mockProc.createProcFile(workerPid, "stat", "broken stat\n");
    args.command = "show";
    args.pid = workerPid;

    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_TRUE(out.str().empty());
    EXPECT_EQ(err.str(), "Error reading process 200: Parsing error\n");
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

    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_EQ(err.str(), "Error reading open files of process 100: Permission denied\n"
                         "Error reading network connections of process 100: Permission denied\n");
    EXPECT_EQ(out.str().find("No open files found."), std::string::npos);
    EXPECT_EQ(out.str().find("No network connections found."), std::string::npos);
}

TEST_F(CliCommandsTest, ShowListsEveryOpenFile) {
    constexpr off_t logSize = 6'291'456;
    const auto logPath = fs::canonical(mockProc.getPath()) / "app.log";
    const utils::ScopedFd log(::open(logPath.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600));
    ASSERT_EQ(::ftruncate(log.get(), logSize), 0);
    ASSERT_TRUE(fs::remove(logPath));
    const utils::ScopedFd sameLog(::fcntl(log.get(), F_DUPFD_CLOEXEC, 0)); // As after 2>&1.
    ASSERT_GE(sameLog.get(), 0);
    const auto emptyPath = logPath.parent_path() / "empty.log";
    const utils::ScopedFd empty(::open(emptyPath.c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600));
    const utils::ScopedFd device(::open("/dev/null", O_RDONLY | O_CLOEXEC));
    ASSERT_GE(device.get(), 0);
    const ChildProcess child; // It has the descriptors of this process and does not change them.
    ProcessAnalyzer realProc("/proc");
    args.command = "show";
    args.pid = child.pid();
    args.selectedColumns.clear();
    args.showOpenFiles = true;
    expectSuccess(realProc);

    const auto files = realProc.getProcessOpenFileDetails(child.pid()).value();
    EXPECT_GT(files.size(), 1U);
    for (const auto& file : files) {
        EXPECT_TRUE(out.str().contains(std::format("\n  fd {:>3}: ", file.fd))) << file.fd << out.str();
    }
    for (const int fd : {log.get(), sameLog.get()}) {
        EXPECT_TRUE(out.str().contains(std::format("\n  fd {:>3}: {} (deleted), 6291456 B\n", fd, logPath.string()))) << out.str();
    }
    EXPECT_TRUE(out.str().contains(std::format("\n  fd {:>3}: {}, 0 B\n", empty.get(), emptyPath.string()))) << out.str();
    EXPECT_TRUE(out.str().contains(std::format("\n  fd {:>3}: /dev/null\n", device.get()))) << out.str();
}

TEST_F(CliCommandsTest, EmptySectionsSaySo) {
    mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .ppid = 0});
    mockProc.createProcFile(0, "stat", "broken\n");
    mockProc.createDirectoryAt(fs::path(std::to_string(workerPid)) / "fd");
    for (const char* file : {"environ", "maps", "limits", "cgroup"}) {
        mockProc.createProcFile(workerPid, file, "");
    }
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showAncestors = args.showChildren = args.showDescendants = args.showOpenFiles = args.showNetworkConnections = true;
    args.showEnv = args.showMemoryMaps = args.showLimits = args.showCgroupInfo = true;

    expectSuccess();
    EXPECT_TRUE(out.str().ends_with(
        "\n\nNo ancestors found.\n\nNo children found.\n\nNo descendants found.\n"
        "\nNo open files found.\n\nNo network connections found.\n"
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

TEST_F(CliCommandsTest, UnreadableProcFolderExitsWithError) {
    ProcessAnalyzer missing(analyzer.getProcPath() / "absent");
    for (const auto& words : std::to_array<std::vector<std::string>>({
             {"list"}, {"summary"}, {"top"},
             {"top", "--mem"}, {"top", "--name", "worker"},
         })) {
        SCOPED_TRACE(testing::PrintToString(words));
        err.str("");
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(runCommand(*parsed, missing), ExitStatus::error);
        EXPECT_TRUE(err.str().starts_with("Error ")) << err.str();
        EXPECT_EQ(out.str(), "");
    }
}

TEST_F(CliCommandsTest, EmptyProcFolderExitsWithError) {
    MockProc emptyProc{"empty_proc"};
    emptyProc.createFileAt("uptime", "1 1\n");
    ProcessAnalyzer emptyAnalyzer{emptyProc.getPath()};
    const std::string expectedError =
        "Error: no process can be read in " + emptyProc.getPath() + ". Is it mounted?\n";

    for (const auto& words : std::to_array<std::vector<std::string>>({
             {"list"},
             {"list", "--output", "json"},
             {"list", "--pid", "1"},
             {"name", "worker"},
             {"user", "alice"},
             {"summary"},
             {"summary", "--output", "json"},
             {"top"},
             {"top", "--mem"},
             {"top", "--io"},
             {"top", "--name", "worker"},
             {"top", "--mem", "--output", "json"},
         })) {
        SCOPED_TRACE(testing::PrintToString(words));
        out.str("");
        err.str("");
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(runCommand(*parsed, emptyAnalyzer), ExitStatus::error);
        EXPECT_EQ(out.str(), "");
        EXPECT_EQ(err.str(), expectedError);
    }

    const auto pids = emptyAnalyzer.getPids();
    ASSERT_TRUE(pids.has_value());
    EXPECT_TRUE(pids->empty());
}

TEST_F(CliCommandsTest, FailedSectionExitsWithError) {
    mockProc.createProcFile(1, "stat", "broken\n");
    const auto sections = std::to_array<std::pair<bool ParsedArguments::*, std::string_view>>({
        {&ParsedArguments::showAncestors, "Error reading ancestors of process 200: Parsing error"},
        {&ParsedArguments::showOpenFiles, "Error reading open files of process 200: "},
        {&ParsedArguments::showNetworkConnections, "Error reading network connections of process 200: "},
        {&ParsedArguments::showThreads, "Error reading threads of process 200: "},
        {&ParsedArguments::showEnv, "Error reading environment of process 200: "},
        {&ParsedArguments::showMemoryMaps, "Error reading memory maps of process 200: "},
        {&ParsedArguments::showLimits, "Error reading resource limits of process 200: "},
        {&ParsedArguments::showCgroupInfo, "Error reading cgroup info of process 200: "},
        {&ParsedArguments::showAffinity, "Error reading CPU affinity of process 200: "},
    });
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showDescendants = true;
    for (const auto& [section, message] : sections) {
        SCOPED_TRACE(message);
        out.str("");
        err.str("");
        args.*section = true;
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
        EXPECT_TRUE(err.str().starts_with(message)) << err.str();
        EXPECT_FALSE(err.str().contains("Analyzer: ")) << err.str();
        EXPECT_FALSE(out.str().contains("\nAncestors:\n")) << out.str();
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

    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_EQ(err.str(), "Error reading threads of process 200: " +
                         std::make_error_code(std::errc::is_a_directory).message() + "\n");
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
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_FALSE(out.str().contains("OWNER=worker"));
    EXPECT_EQ(err.str(), "Error reading environment of process 200: Permission denied\n"
                         "Error reading performance of process 200: Permission denied\n");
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
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_TRUE(out.str().contains("worker\n"));
    EXPECT_FALSE(out.str().contains("OWNER=replacement"));
    EXPECT_EQ(err.str(), "Error reading environment of process 200: Process not found\n");
}

TEST_F(ShowSectionOwnerTest, MissingProcessDoesNotReportEmptyChildrenOrDescendants) {
    const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
    ASSERT_EQ(::mkfifo((dir / "io").c_str(), 0600), 0);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showAncestors = true;
    args.showChildren = true;
    args.showDescendants = true;

    // The initial record ends with the I/O read, before the sections are requested.
    const std::jthread ending([&] {
        const std::ofstream io(dir / "io");
        fs::rename(dir, analyzer.getProcPath() / "old");
    });
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_FALSE(out.str().contains("Ancestors:"));
    EXPECT_FALSE(out.str().contains("No ancestors found."));
    EXPECT_FALSE(out.str().contains("No children found."));
    EXPECT_FALSE(out.str().contains("No descendants found."));
    EXPECT_EQ(err.str(), "Error reading ancestors of process 200: Process not found\n"
                         "Error reading children of process 200: Process not found\n"
                         "Error reading descendants of process 200: Process not found\n");
}

TEST_F(CliCommandsTest, PortsAreShown) {
    mockProc.createFdDir(parentPid, {{2, "socket:[10001]"}, {3, "socket:[10002]"}, {4, "socket:[10003]"}, {5, "socket:[10004]"}});
    mockProc.createSymlinkAt("net", "100/net"); // on Linux a link to self/net
    constexpr bool littleEndian = std::endian::native == std::endian::little;
    const std::string loopback4 = littleEndian ? "0100007F" : "7F000001";
    const std::string loopback6 = littleEndian ? "00000000000000000000000001000000" : "00000000000000000000000000000001";
    const std::string rest = " 00000000:00000000 00:00000000 00000000 1000 0 ";
    mockProc.createFileAt("100/net/tcp", "header\n0: " + loopback4 + ":1F90 " + loopback4 + ":0050 01" + rest + "10001\n"
                                         "1: 00000000:1F90 00000000:0000 0A" + rest + "10004\n");
    mockProc.createFileAt("100/net/tcp6",
        "header\n0: " + loopback6 + ":1F90 00000000000000000000000000000000:0000 0A" + rest + "10002\n"
        "1: FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF:1F90 FFFFFFFFFFFFFFFFFFFFFFFF00000000:FFFF 01" + rest + "10003\n");
    args.command = "show";
    args.pid = parentPid;
    args.selectedColumns.clear();
    args.showNetworkConnections = true;
    expectSuccess();

    const auto output = out.str();
    EXPECT_EQ(output.substr(std::min(output.find("\nNetwork"), output.size())),
        "\nNetwork Connections:\n"
        "  Proto    Local Address                                  Remote Address                          State\n"
        "  -----------------------------------------------------------------------------------------------------------\n"
        "  TCP      127.0.0.1:8080                                 127.0.0.1:80                            ESTABLISHED\n"
        "  TCP      0.0.0.0:8080                                   *:*                                     LISTEN\n"
        "  TCP6     [::1]:8080                                     *:*                                     LISTEN\n"
        "  TCP6     [ffff:ffff:ffff:ffff:ffff:ffff:ffff:ffff]:8080 [ffff:ffff:ffff:ffff:ffff:ffff::]:65535 ESTABLISHED\n");
}

TEST_F(CliCommandsTest, AncestorsStartWithTheRecordedParent) {
    mockProc.createStat(parentPid, {.pid = parentPid, .comm = "parent", .ppid = 300});
    mockProc.buildProcess(300).withName("service").withParent(1).create();
    mockProc.buildProcess(1).withName("init").create();
    printProcessTable({analyzer.getProcessDetails(parentPid).value(), analyzer.getProcessDetails(300).value(),
                       analyzer.getProcessDetails(1).value()}, getDefaultColumnsForTable(false), false);
    const auto expected = "\nAncestors:\n" + out.str();
    out.str("");
    const auto parsed = parseCommand({"show", "200", "--ancestors"});
    ASSERT_TRUE(parsed);
    args = *parsed;

    // Reparent the worker after its stat has been read.
    const auto dir = analyzer.getProcPath() / "200";
    ASSERT_EQ(::mkfifo((dir / "io").c_str(), 0600), 0);
    const std::jthread reparent([&] {
        const std::ofstream io(dir / "io");
        fs::rename(dir / "io", dir / "old-io");
        mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .ppid = 1});
    });
    expectSuccess();
    EXPECT_TRUE(out.str().starts_with("PID:")) << out.str();
    EXPECT_TRUE(out.str().ends_with(expected)) << out.str();
}

TEST_F(CliCommandsTest, AncestorsStopAtMissingOrNewerParents) {
    mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .ppid = parentPid, .starttime = 30});
    mockProc.createStat(parentPid, {.pid = parentPid, .comm = "parent", .ppid = 1, .starttime = 10});
    const auto parsed = parseCommand({"pid", "200", "--ancestors", "-o", "vertical"});
    ASSERT_TRUE(parsed);
    args = *parsed;
    printProcessTable({analyzer.getProcessDetails(parentPid).value()}, getDefaultColumnsForTable(false), false);
    const auto parentOnly = "\nAncestors:\n" + out.str();
    const auto check = [&](std::string_view expected) {
        out.str("");
        expectSuccess();
        EXPECT_TRUE(out.str().ends_with(expected)) << out.str();
    };
    check(parentOnly);
    mockProc.createDirectoryAt("1");
    check(parentOnly);
    mockProc.createStat(1, {.pid = 1, .comm = "replacement", .starttime = 11});
    check(parentOnly);
    mockProc.createStat(parentPid, {.pid = parentPid, .comm = "replacement", .starttime = 31});
    check("\nNo ancestors found.\n");
}

TEST_F(CliCommandsTest, HiddenParentEndsTheAncestorTable) {
    if (::geteuid() == 0) GTEST_SKIP() << "Root can read the locked stat file";
    const ScopedPermissionsGuard locked(analyzer.getProcPath() / "100/stat", fs::perms::none);
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showAncestors = true;
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("\nNo ancestors found.\n")) << out.str();
}

TEST_F(CliCommandsTest, AncestorsStopBeforeRepeatingAPid) {
    args.command = "show";
    args.pid = workerPid;
    args.selectedColumns.clear();
    args.showAncestors = true;
    constexpr rlimit cpuSeconds{.rlim_cur = 3, .rlim_max = 3};
    constexpr int grandparentPid = 300;
    mockProc.createStat(parentPid, {.pid = parentPid, .comm = "parent", .ppid = grandparentPid});
    for (const int repeated : {workerPid, parentPid, grandparentPid}) {
        SCOPED_TRACE(repeated);
        mockProc.createStat(grandparentPid, {.pid = grandparentPid, .comm = "service", .ppid = repeated});
        printProcessTable({analyzer.getProcessDetails(parentPid).value(), analyzer.getProcessDetails(grandparentPid).value()},
                          getDefaultColumnsForTable(false), false);
        const auto expected = "\nAncestors:\n" + out.str();
        out.str("");
        EXPECT_EXIT({
            ::setrlimit(RLIMIT_CPU, &cpuSeconds);
            ::_exit(runCommand(args, analyzer) == ExitStatus::ok && out.str().ends_with(expected) ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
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
    EXPECT_TRUE(out.str().ends_with(
        "\nDescendants:\n"
        "PID      USER            STATE        RSS(KB)    NAME\n"
        "-------- --------------- ------------ ---------- -------------------------\n"
        "100      N/A             R            120        parent\n"
        "200      N/A             R            300          worker\n"
        "300      N/A             R            0              grandchild\n")) << out.str();

    args.noTruncateCmdline = true;
    expectSuccess();
    EXPECT_TRUE(out.str().ends_with("     grandchild  grandchild --leaf\n")) << out.str();
}

TEST_F(SectionErrorTest, SearchesHoldOnlyTheCommandLinesTheyNeed) {
#if __has_feature(address_sanitizer)
    GTEST_SKIP() << "The address sanitizer needs more memory than this test allows";
#endif
    // Each check starts a new process, which has no memory left over from other tests.
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    // A record holds up to 128 KiB of a command line, so all of them together take 16 MiB, or more with large pages.
    constexpr int children = 128;
    constexpr std::size_t mib = 1024UZ * 1024UZ;
    const auto pageSize = static_cast<rlim_t>(::sysconf(_SC_PAGESIZE));
    mockProc.createFileAt("cmdline", std::string(mib, 'x'));
    for (int pid = workerPid + 1; pid <= workerPid + children; ++pid) {
        mockProc.createStat(pid, {.pid = pid, .comm = "child", .ppid = parentPid});
        mockProc.createSymlinkAt(std::to_string(pid) + "/cmdline", "../cmdline");
    }
    const auto expectFits = [&](rlim_t commandLines, const std::string& end, int expectedStatus) {
        // Allow 8 MiB for everything else.
        rlim_t pages = 0;
        ASSERT_TRUE(std::ifstream("/proc/self/statm") >> pages);
        const auto limit = (pages * pageSize) + (commandLines * ((mib / 8) + pageSize)) + (8 * mib);
        const rlimit memory{.rlim_cur = limit, .rlim_max = limit};
        EXPECT_EXIT({
            if (::setrlimit(RLIMIT_AS, &memory) != 0) ::_exit(2);
            const bool fits = runCommand(args, analyzer) == expectedStatus && out.str().ends_with(end);
            // The new process has a proc tree of its own, and no destructor runs.
            std::error_code ignored;
            fs::remove_all(analyzer.getProcPath(), ignored);
            ::_exit(fits ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    };

    args.networkLocalPort = 1;
    expectFits(0, "No processes found matching criteria.\n", ExitStatus::noMatch);

    args = {};
    args.command = "show";
    args.pid = workerPid;
    args.showChildren = true;
    expectFits(0, "\nNo children found.\n", ExitStatus::ok);

    args.showChildren = false;
    args.pid = parentPid;
    args.showDescendants = true;
    expectFits(children, "\n328      N/A             R            0            child\n", ExitStatus::ok);
}

TEST_F(CliCommandsTest, SummaryJson) {
    args.command = "summary";
    args.outputFormat = "json";

    expectSuccess();

    EXPECT_EQ(withoutReportTime(out.str()),
              "{\"process_count\": 2, \"by_state\": {\"R\": 2}, \"zombie_count\": 0, "
              "\"total_threads\": 2, \"total_rss_kb\": 420, \"total_vm_kb\": 4200}\n");

    out.str("");
    args.name = "absent";
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
    EXPECT_TRUE(err.str().empty()) << err.str();
    EXPECT_EQ(withoutReportTime(out.str()),
              "{\"process_count\": 0, \"by_state\": {}, \"zombie_count\": 0, "
              "\"total_threads\": 0, \"total_rss_kb\": 0, \"total_vm_kb\": 0}\n");
}

TEST_F(MachineOutputTest, NdjsonWritesOneObjectPerLine) {
    args.outputFormat = "ndjson";
    const auto check = [&](std::initializer_list<std::string_view> objects, int status = ExitStatus::ok) {
        SCOPED_TRACE(args.command);
        out.str("");
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), status);
        std::istringstream lines(out.str());
        std::string line;
        std::string first;
        for (const auto& object : objects) {
            ASSERT_TRUE(std::getline(lines, line)) << out.str();
            EXPECT_FALSE(lines.eof()) << "Missing final newline";
            EXPECT_EQ(withoutReportTime(line), object);
            const auto time = line.substr(0, line.find(','));
            if (first.empty()) first = time;
            EXPECT_EQ(time, first);
        }
        EXPECT_FALSE(std::getline(lines, line)) << line;
    };

    args.command = "summary";
    check({R"({"process_count": 2, "by_state": {"R": 2}, "zombie_count": 0, )"
           R"("total_threads": 2, "total_rss_kb": 420, "total_vm_kb": 4200})"});
    args.name = "absent";
    check({R"({"process_count": 0, "by_state": {}, "zombie_count": 0, )"
           R"("total_threads": 0, "total_rss_kb": 0, "total_vm_kb": 0})"}, ExitStatus::noMatch);
    args.name.reset();

    args.command = "system";
    mockProc.createFileAt("loadavg", "0.25 0.5 1.5 1/2 200\n");
    mockProc.createFileAt("mounts", "");
    check({R"({"load_average": {"one": 0.25, "five": 0.5, "fifteen": 1.5}, "disk_usage": []})"});
    EXPECT_TRUE(err.str().contains("Error reading memory: ")) << err.str();

    args.command = "top";
    args.selectedColumns = {"pid", "rss", "name"};
    args.topByMem = true;
    check({R"({"pid": 200, "rss_kb": 300, "name": "worker"})",
           R"({"pid": 100, "rss_kb": 120, "name": "parent"})"});
    args.topByMem = false;
    check({R"({"pid": 100, "cpu_percent": 0, "rss_kb": 120, "name": "parent"})",
           R"({"pid": 200, "cpu_percent": 0, "rss_kb": 300, "name": "worker"})"});
    mockProc.createProcFile(workerPid, "io", "read_bytes: 0\nwrite_bytes: 0\n");
    args.topByIo = true;
    check({R"({"pid": 200, "read_bytes_per_sec": 0, "write_bytes_per_sec": 0, "cpu_percent": 0, "rss_kb": 300, "name": "worker"})",
           R"({"pid": 100, "read_bytes_per_sec": null, "write_bytes_per_sec": null, "cpu_percent": 0, "rss_kb": 120, "name": "parent"})"});
    EXPECT_TRUE(err.str().starts_with("Note: some processes come last")) << err.str();
}

TEST_F(MachineOutputTest, SystemJsonRepairsNetworkInterfaceNames) {
    mockProc.createFileAt("net/dev", "header\nheader\neth\xFF: 1 2 0 0 0 0 0 0 3 4 0 0\n");
    args.command = "system";
    args.outputFormat = "json";

    EXPECT_EQ(runCommand(args, analyzer), 0);

    EXPECT_NE(out.str().find("\"interface\": \"eth\uFFFD\""), std::string::npos);
    EXPECT_EQ(out.str().find('\xFF'), std::string::npos);
}

TEST_F(MachineOutputTest, TopJsonRepairsProcessNames) {
    constexpr int oddNamePid = 300;
    mockProc.createSystemStat(MockProc::SystemStatData{});
    mockProc.buildProcess(oddNamePid).withName("odd\"\xFF").withStatusField("VmRSS", "400 kB").create();
    args.command = "top";
    args.outputFormat = "json";
    args.topCount = 1;

    for (const auto& [byMem, byIo, metric] : {
             std::tuple{true, false, R"("rss_kb": 400)"},
             std::tuple{false, false, R"("cpu_percent": 0)"},
             std::tuple{false, true, R"("read_bytes_per_sec": null, "write_bytes_per_sec": null, "cpu_percent": 0)"},
         }) {
        SCOPED_TRACE(metric);
        args.topByMem = byMem;
        args.topByIo = byIo;
        if (!byMem) args.pid = oddNamePid; // all rates are equal
        args.filtered = !byMem;
        out.str("");
        EXPECT_EQ(runCommand(args, analyzer), 0);
        EXPECT_EQ(err.str().empty(), !byIo) << err.str(); // a note explains the unreadable counters
        EXPECT_EQ(out.str(), std::string{"[{\"pid\": 300, "} + metric + ", \"name\": \"odd\\\"\uFFFD\"}]\n");
    }
}

TEST_F(CliCommandsTest, SignalZeroReportsSuccessfulProbe) {
    const ChildProcess child;
    ProcessAnalyzer realProc("/proc");
    args.command = "signal";
    args.pid = child.pid();
    args.signalNumber = 0;
    expectSuccess(realProc);
    EXPECT_EQ(out.str(), "Process " + std::to_string(child.pid()) + " exists and can be signaled.\n");
}

TEST_F(CliCommandsTest, SignalReachesTheProcess) {
    const ChildProcess child;
    ProcessAnalyzer realProc("/proc");
    args.command = "signal";
    args.pid = child.pid();
    args.signalNumber = SIGKILL; // A parent process cannot block this one.
    expectSuccess(realProc);
    ASSERT_EQ(out.str(), std::format("Sent signal {} to process {}.\n", SIGKILL, child.pid()));

    int status = 0;
    ASSERT_EQ(::waitpid(child.pid(), &status, 0), child.pid());
    EXPECT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << status;
}

TEST_F(CliCommandsTest, ReniceSetsTheNiceValue) {
    constexpr int niceValue = 18; // An ordinary user can only raise it, up to 19.
    const ChildProcess other;
    if (::setpriority(PRIO_PROCESS, static_cast<id_t>(other.pid()), niceValue) != 0) {
        GTEST_SKIP() << "setpriority() is not permitted here.";
    }
    const ChildProcess child;
    ProcessAnalyzer realProc("/proc");
    args.command = "renice";
    args.pid = child.pid();
    args.niceValue = niceValue;
    expectSuccess(realProc);
    EXPECT_EQ(out.str(), std::format("Set nice value of the main thread of process {} to {}.\n", child.pid(), niceValue));
    EXPECT_EQ(::getpriority(PRIO_PROCESS, static_cast<id_t>(child.pid())), niceValue);
}

TEST_F(CliCommandsTest, ControlCommandsReportARefusedProcess) {
    // The library changes no process that it finds in another proc tree than that of this system.
    const ChildProcess child;
    args.pid = child.pid();
    args.signalNumber = 0;
    args.niceValue = 0;
    args.affinityCpus = {0};
    for (const auto& [command, action] : {
             std::pair{"signal", "sending signal 0 to"},
             std::pair{"renice", "setting nice value 0 on"},
             std::pair{"affinity", "setting CPU affinity on"},
         }) {
        SCOPED_TRACE(command);
        args.command = command;
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
        EXPECT_EQ(out.str(), "");
        EXPECT_TRUE(err.str().starts_with(std::format("Error {} process {}: ", action, child.pid()))) << err.str();
    }
}

TEST_F(CliCommandsTest, ControlCommandsExitNoMatchForAbsentPid) {
    mockProc.createFileAt("self/status", std::format("Name:\ttest\nTgid:\t{}\n", ::getpid()));
    args.pid = absentPid;
    args.signalNumber = 18;
    args.niceValue = 5;
    args.affinityCpus = {0};
    for (const auto& [command, action] : {
             std::pair{"signal", "sending signal 18 to"},
             std::pair{"renice", "setting nice value 5 on"},
             std::pair{"affinity", "setting CPU affinity on"},
         }) {
        SCOPED_TRACE(command);
        args.command = command;
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_EQ(out.str(), "");
        EXPECT_EQ(err.str(), std::format("Error {} process {}: Process not found\n", action, absentPid));
    }
}

TEST_F(CliCommandsTest, AffinitySetsAndPrintsTheCpus) {
    const ChildProcess child;
    ProcessAnalyzer realProc("/proc");
    args.command = "affinity";
    args.pid = child.pid();
    const auto cpusOfChild = [&] {
        cpu_set_t mask;
        EXPECT_EQ(::sched_getaffinity(child.pid(), sizeof(mask), &mask), 0);
        std::vector<int> cpus;
        for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
            if (CPU_ISSET(static_cast<size_t>(cpu), &mask) != 0) cpus.push_back(cpu);
        }
        return cpus;
    };
    const auto initial = cpusOfChild();
    const std::vector lastOne{initial.back()};
    std::vector<int> tooMany(CPU_SETSIZE); // The kernel leaves out those that this machine does not have.
    std::ranges::iota(tooMany, 0);
    for (const auto& wanted : {lastOne, tooMany}) {
        args.affinityCpus = wanted;
        out.str("");
        expectSuccess(realProc);

        const auto cpus = cpusOfChild();
        EXPECT_TRUE(wanted == tooMany ? std::ranges::includes(cpus, initial) : wanted == cpus);
        std::string expected = "Set CPU affinity of the main thread of process " + std::to_string(child.pid()) + " to";
        for (const int cpu : cpus) expected += " " + std::to_string(cpu);
        EXPECT_EQ(out.str(), expected + ".\n");
    }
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

    args.selectedColumns.clear();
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
    threadOpts.name = "main";
    mockProc.addThread(targetPid, targetPid, threadOpts);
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
    const auto hz = static_cast<double>(ProcessAnalyzer::getSystemClockTicksPerSecond().value());
    const std::string expectedUser = std::format("{:.2f}", static_cast<double>(userTicks) / hz);
    const std::string expectedKernel = std::format("{:.2f}", static_cast<double>(kernelTicks) / hz);
    expectSuccess();
    EXPECT_EQ(out.str(),
        std::format(
            "PID:               400\n"
            "PPID:              1\n"
            "UID:               N/A\n"
            "User:              N/A\n"
            "Name:              app\\x1b[31m\\n\n"
            "State:             R\n"
            "Nice Value:        0\n"
            "RSS Memory:        0 KB\n"
            "Virtual Memory:    0 KB\n"
            "Swap Memory:       0 KB\n"
            "Threads:           1\n"
            "Start Time (UTC):  N/A\n"
            "Elapsed Time:      N/A\n"
            "Executable Path:   /tmp/exe\\x1b[33mpath\n"
            "Working Directory: /tmp/cwd\\tdir\n"
            "CPU User Time:     0.00 s\n"
            "CPU Kernel Time:   0.00 s\n"
            "IO Read:           N/A\n"
            "IO Write:          N/A\n"
            "Command:           app \\t\\x1b[32marg\n"
            "\nOpen Files:\n"
            "  fd  12: /tmp/open\\x1b[34mfile\n"
            "\nThreads:\n"
            "  TID      State User (s)     Kernel (s)   Name\n"
            "  ---------------------------------------------------------\n"
            "  400      D     {:<12} {:<12} main\n"
            "  401      D     {:<12} {:<12} thr\\x1b[31m\\t1\n"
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
            "  0::/init.scope\n",
            expectedUser, expectedKernel, expectedUser, expectedKernel));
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
        .withCmdline({"bin", "\x1b[31mred\xff"})
        .create();

    args.pid = rawPid;
    args.selectedColumns = {"cmdline"};

    args.singleField = "cmdline";
    expectSuccess();
    EXPECT_EQ(out.str(), "bin \x1b[31mred\xff\n");

    out.str("");
    args.singleField.reset();
    args.outputFormat = "csv";
    expectSuccess();
    EXPECT_EQ(out.str(), "cmdline\nbin \x1b[31mred\xff\n");

    out.str("");
    args.outputFormat = "json";
    expectSuccess();
    EXPECT_NE(out.str().find("\"cmdline\": \"bin \\u001b[31mred\uFFFD\""), std::string::npos) << out.str();

    out.str("");
    args.outputFormat = "ndjson";
    expectSuccess();
    EXPECT_EQ(out.str(), "{\"cmdline\": \"bin \\u001b[31mred\uFFFD\"}\n");
}

} // namespace
