// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/output.h"
#include "cli/command_test.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/string.h"
#include "utils/testing_framework.h"
#include "utils/time.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <clocale>
#include <format>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

using namespace process_analyzer;

namespace {
constexpr pid_t kPid = 1234;
constexpr pid_t kPpid = 1;
constexpr uid_t kUid = 1000;
constexpr long long kRss = 2048;
constexpr long long kVm = 4096;
constexpr long kThreads = 3;

ProcessInfo makeProcess() {
    ProcessInfo info;
    info.pid = kPid;
    info.ppid = kPpid;
    info.uid = kUid;
    info.uidKnown = true;
    info.username = "alice";
    info.name = "bash";
    info.state = "S";
    info.residentMemoryKB = kRss;
    info.virtualMemoryKB = kVm;
    info.threadCount = kThreads;
    info.cmdline = "bash -c true";
    return info;
}
} // namespace

// JSON string values must escape control characters, otherwise the output is
// not valid JSON (RFC 8259 §7).
TEST(OutputTest, JsonEscapesControlCharacters) {
    ProcessInfo info = makeProcess();
    info.name = "a\tb\nc";

    testing::internal::CaptureStdout();
    printProcessJson({info}, {"pid", "name"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("\\t"), std::string::npos);
    EXPECT_NE(out.find("\\n"), std::string::npos);
    // No raw control byte leaked into the JSON string.
    EXPECT_EQ(out.find('\t'), std::string::npos);
    EXPECT_EQ(out.find("a\tb"), std::string::npos);
}

TEST(OutputTest, JsonEscapesQuoteAndBackslash) {
    ProcessInfo info = makeProcess();
    info.name = "a\"b\\c";

    testing::internal::CaptureStdout();
    printProcessJson({info}, {"name"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("\\\""), std::string::npos); // escaped double-quote
    EXPECT_NE(out.find("\\\\"), std::string::npos); // escaped backslash
}

TEST(OutputTest, JsonEmitsNumericColumnsUnquoted) {
    ProcessInfo info = makeProcess();

    testing::internal::CaptureStdout();
    printProcessJson({info}, {"pid"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("\"pid\": 1234"), std::string::npos);
    EXPECT_EQ(out.find("\"pid\": \"1234\""), std::string::npos);
}

TEST(OutputTest, CsvQuotesCommasAndDoublesEmbeddedQuotes) {
    ProcessInfo info = makeProcess();
    info.name = "a\"b";
    info.username = "a,b";
    info.cmdline = R"(tool "a,b")";

    testing::internal::CaptureStdout();
    printProcessCsv({info}, {"name", "user", "cmdline"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "name,user,cmdline\n" R"("a""b","a,b","tool ""a,b""")" "\n");
}

TEST(OutputTest, TablePrintsUppercasedHeader) {
    ProcessInfo info = makeProcess();

    testing::internal::CaptureStdout();
    printProcessTable({info}, {"pid", "name"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("PID"), std::string::npos);
    EXPECT_NE(out.find("NAME"), std::string::npos);
    EXPECT_NE(out.find("bash"), std::string::npos);
}

TEST(OutputTest, TableShowsResidentAndVirtualMemory) {
    testing::internal::CaptureStdout();
    printProcessTable({makeProcess()}, {"rss", "vm"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(out.ends_with("\n2048       4096\n")) << out;
}

TEST(OutputTest, CsvQuotesValuesContainingLineBreaks) {
    ProcessInfo info = makeProcess();
    for (const std::string value : {"a\nb", "a\rb"}) {
        info.cmdline = value;
        testing::internal::CaptureStdout();
        printProcessCsv({info}, {"cmdline"});
        EXPECT_EQ(testing::internal::GetCapturedStdout(), "cmdline\n\"" + value + "\"\n");
    }
}

TEST(OutputTest, TableAndCsvWriteRowsWithoutFlushing) {
    class CountingOutputBuffer : public std::stringbuf {
    public:
        int flushes = 0;

    private:
        int sync() override {
            ++flushes;
            return std::stringbuf::sync();
        }
    } buffer;

    const std::vector<ProcessInfo> procs{makeProcess(), makeProcess()};
    const auto flags = std::cout.flags();
    auto* original = std::cout.rdbuf(&buffer);
    printProcessTable(procs, {"name"}, false);
    printProcessCsv(procs, {"name"});
    std::cout.rdbuf(original);
    std::cout.flags(flags);

    EXPECT_EQ(buffer.flushes, 0);
}

TEST(OutputTest, JsonEmitsArraySeparatorBetweenObjects) {
    ProcessInfo first = makeProcess();
    ProcessInfo second = makeProcess();
    second.pid = first.pid + 1;

    testing::internal::CaptureStdout();
    printProcessJson({first, second}, {"pid"});
    const std::string out = testing::internal::GetCapturedStdout();

    ASSERT_FALSE(out.empty());
    EXPECT_EQ(out.front(), '[');
    EXPECT_NE(out.find(']'), std::string::npos);
    EXPECT_NE(out.find("},\n"), std::string::npos); // separator between objects
}

TEST(OutputTest, VerticalDetailsPrintsLabelledFields) {
    ProcessInfo info = makeProcess();

    testing::internal::CaptureStdout();
    printVerticalProcessDetails(info);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("PID:"), std::string::npos);
    EXPECT_NE(out.find("bash"), std::string::npos);
}

TEST(OutputTest, TableIncludesCwdColumn) {
    ProcessInfo info = makeProcess();
    info.currentWorkingDirectory = "/home/alice/work";

    testing::internal::CaptureStdout();
    printProcessTable({info}, {"pid", "cwd"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("CWD"), std::string::npos);
    EXPECT_NE(out.find("/home/alice/work"), std::string::npos);
}

TEST(OutputTest, VerticalDetailsPrintsWorkingDirectory) {
    ProcessInfo info = makeProcess();
    info.currentWorkingDirectory = "/tmp/mydir";

    testing::internal::CaptureStdout();
    printVerticalProcessDetails(info);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("Working Directory:"), std::string::npos);
    EXPECT_NE(out.find("/tmp/mydir"), std::string::npos);
}

TEST(OutputTest, VerticalDetailsPrintsIoStats) {
    constexpr long long kIoRead = 123456;
    constexpr long long kIoWrite = 654321;
    ProcessInfo info = makeProcess();
    info.ioReadBytes = kIoRead;
    info.ioWriteBytes = kIoWrite;
    info.ioAvailable = true;

    testing::internal::CaptureStdout();
    printVerticalProcessDetails(info);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("IO Read:"), std::string::npos);
    EXPECT_NE(out.find("IO Write:"), std::string::npos);
    EXPECT_NE(out.find("123456"), std::string::npos);
    EXPECT_NE(out.find("654321"), std::string::npos);
}

TEST(OutputTest, ShowsUnknownValuesAndLabelsUtcInText) {
    constexpr uid_t tenDigitUid = 4000000000U;
    auto known = makeProcess();
    known.uid = tenDigitUid;
    known.startTimeKnown = true;
    known.elapsedSeconds = 0;
    known.executablePath = "/bin/bash";
    known.currentWorkingDirectory = "/home/alice";
    constexpr int normalPriority = 20;
    ProcessInfo unknown;
    unknown.priority = normalPriority;

    testing::internal::CaptureStdout();
    printVerticalProcessDetails(unknown);
    const auto vertical = testing::internal::GetCapturedStdout();
    for (const auto* line : {
             "UID:               N/A\n", "User:              N/A\n", "Nice Value:        0\n",
             "Swap Memory:       N/A\n",
             "Start Time (UTC):  N/A\n", "Elapsed Time:      N/A\n",
             "Executable Path:   N/A\n", "Working Directory: N/A\n",
             "CPU User Time:     0.00 s\n", "CPU Kernel Time:   0.00 s\n",
             "IO Read:           N/A\n", "IO Write:          N/A\n",
             "Command:           \n",
         }) {
        EXPECT_NE(vertical.find(line), std::string::npos) << line << '\n' << vertical;
    }
    testing::internal::CaptureStdout();
    printVerticalProcessDetails(known); // with an owner, but without a swap size
    EXPECT_TRUE(testing::internal::GetCapturedStdout().contains("Swap Memory:       N/A\n"));

    testing::internal::CaptureStdout();
    printProcessTable({known, unknown}, {"uid", "user", "start-time", "elapsed-time", "exec-path", "cwd"}, false);
    const auto table = testing::internal::GetCapturedStdout();
    EXPECT_NE(table.find("START-TIME (UTC)"), std::string::npos);
    EXPECT_EQ(table.find("1970-01-01 00:00:00"), table.rfind("1970-01-01 00:00:00"));
    EXPECT_NE(table.find("1970-01-01 00:00:00"), std::string::npos);
    EXPECT_NE(table.find("4000000000 alice           1970-01-01 00:00:00    0s"), std::string::npos) << table;
    EXPECT_NE(table.find("N/A        N/A             N/A                    N/A              "
                         "N/A                            N/A"),
              std::string::npos) << table;
}

TEST(OutputTest, JsonAndNdjsonUseNumericNiceAndNullForUnknownValues) {
    constexpr int negativeNice = -5;
    auto known = makeProcess();
    known.startTimeKnown = true;
    known.elapsedSeconds = 0;
    known.nice = negativeNice;
    const std::vector<ProcessInfo> records{known, ProcessInfo{}};
    const std::vector<std::string> columns{"uid", "start-time", "elapsed-time", "nice"};

    testing::internal::CaptureStdout();
    printProcessJson(records, columns);
    const auto json = testing::internal::GetCapturedStdout();
    EXPECT_EQ(json, "[\n  {\n    \"uid\": 1000,\n    \"start_time\": \"1970-01-01T00:00:00Z\",\n"
                    "    \"elapsed_time_seconds\": 0,\n    \"nice\": -5\n  },\n  {\n"
                    "    \"uid\": null,\n    \"start_time\": null,\n    \"elapsed_time_seconds\": null,\n    \"nice\": 0\n  }\n]\n");

    testing::internal::CaptureStdout();
    printProcessNdjson(records, columns);
    const auto ndjson = testing::internal::GetCapturedStdout();
    EXPECT_EQ(ndjson, "{\"uid\": 1000, \"start_time\": \"1970-01-01T00:00:00Z\", \"elapsed_time_seconds\": 0, \"nice\": -5}\n"
                      "{\"uid\": null, \"start_time\": null, \"elapsed_time_seconds\": null, \"nice\": 0}\n");
}

TEST(OutputTest, StartTicksDoNotNeedBootTime) {
    constexpr unsigned long long ticks = 4'320'000'045;
    MockProc mockProc{"start_ticks"};
    mockProc.buildProcess(parentPid).withStat({.comm = "first", .starttime = 0}).create();
    mockProc.buildProcess(workerPid).withStat({.comm = "worker", .starttime = ticks}).create();

    const auto check = [&](const std::vector<std::string>& words, std::string_view expected) {
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed) << testing::PrintToString(words);
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), expected);
    };
    check({"list", "--columns", "start-time,start-ticks", "-o", "ndjson"},
          "{\"start_time\": null, \"start_ticks\": 0}\n{\"start_time\": null, \"start_ticks\": 4320000045}\n");
    check({"list", "--columns", "start-time,start-ticks", "-o", "csv"},
          "start_time,start_ticks\nN/A,0\nN/A,4320000045\n");
    check({"list", "--field", "start-ticks"}, "0\n4320000045\n");
    check({"top", "--pid", "200", "--sample", "1", "--columns", "start-ticks", "-o", "json"},
          "[{\"pid\": 200, \"cpu_percent\": 0, \"start_ticks\": 4320000045}]\n");
}

TEST(OutputTest, UnknownOwnerAndPathsAreNullOrNaWhileEmptyCmdlineStaysEmpty) {
    ProcessInfo unknown;
    const std::vector<std::string> columns{"user", "swap", "exec-path", "cwd", "cmdline"};

    testing::internal::CaptureStdout();
    printProcessJson({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "[\n  {\n    \"user\": null,\n    \"swap_kb\": null,\n    \"exec_path\": null,\n    \"cwd\": null,\n    \"cmdline\": \"\"\n  }\n]\n");

    testing::internal::CaptureStdout();
    printProcessNdjson({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "{\"user\": null, \"swap_kb\": null, \"exec_path\": null, \"cwd\": null, \"cmdline\": \"\"}\n");

    testing::internal::CaptureStdout();
    printProcessCsv({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "user,swap_kb,exec_path,cwd,cmdline\nN/A,N/A,N/A,N/A,\n");

    for (const auto& [field, expected] : std::array{
             std::pair{"user", "N/A\n"},
             std::pair{"exec-path", "N/A\n"},
             std::pair{"cwd", "N/A\n"},
             std::pair{"cmdline", "\n"},
         }) {
        testing::internal::CaptureStdout();
        printProcessField({unknown}, field);
        EXPECT_EQ(testing::internal::GetCapturedStdout(), expected) << field;
    }

    testing::internal::CaptureStdout();
    printProcessTable({unknown}, columns, false);
    const auto table = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(table.ends_with("\nN/A             N/A        N/A                            N/A\n")) << table;

    testing::internal::CaptureStdout();
    printProcessTable({unknown}, {"cmdline"}, false);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "CMDLINE\n" + std::string(40, '-') + "\n\n");
}

TEST(OutputTest, SortColumnsShowTicksBytesAndKernelPriority) {
    const auto hz = static_cast<double>(ProcessAnalyzer::getSystemClockTicksPerSecond().value());
    constexpr long long readBytes = 1234567890123456789LL;
    constexpr long long writeBytes = 4294967296LL;
    constexpr long long userTicks = 3;
    constexpr long long kernelTicks = 2;
    auto known = makeProcess();
    known.cpuUserTimeTicks = userTicks;
    known.cpuKernelTimeTicks = kernelTicks;
    known.ioAvailable = true;
    known.ioReadBytes = readBytes;
    known.ioWriteBytes = writeBytes;
    known.priority = -2;
    const std::string totalSec = std::format("{:.2f}", static_cast<double>(userTicks + kernelTicks) / hz);
    const std::string userSec = std::format("{:.2f}", static_cast<double>(userTicks) / hz);
    const std::string kernelSec = std::format("{:.2f}", static_cast<double>(kernelTicks) / hz);
    const std::vector<ProcessInfo> records{known, ProcessInfo{}};
    const std::vector<std::string> columns{
        "cpu-time", "cpu-user-time", "cpu-kernel-time", "io-read", "io-write", "priority",
    };

    testing::internal::CaptureStdout();
    printProcessTable(records, columns, false);
    const auto table = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(table.starts_with("CPU-TIME(S) CPU-USER-TIME(S) CPU-KERNEL-TIME(S) "
                                  "IO-READ(B)       IO-WRITE(B)      PRIORITY")) << table;
    EXPECT_TRUE(table.contains(std::format("\n{:<11} {:<16} {:<18} 1234567890123456789 4294967296       -2",
                                           totalSec, userSec, kernelSec))) << table;
    EXPECT_TRUE(table.contains("N/A              N/A")) << table;

    testing::internal::CaptureStdout();
    printProcessCsv(records, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              std::format("cpu_time_seconds,cpu_user_time_seconds,cpu_kernel_time_seconds,io_read_bytes,io_write_bytes,priority\n"
                          "{},{},{},1234567890123456789,4294967296,-2\n0.00,0.00,0.00,N/A,N/A,0\n",
                          totalSec, userSec, kernelSec));

    for (const auto print : {printProcessJson, printProcessNdjson}) {
        testing::internal::CaptureStdout();
        print(records, columns);
        const auto output = testing::internal::GetCapturedStdout();
        for (const auto& entry : {
                 std::format("\"cpu_time_seconds\": {}", totalSec),
                 std::format("\"cpu_user_time_seconds\": {}", userSec),
                 std::format("\"cpu_kernel_time_seconds\": {}", kernelSec),
                 std::string{"\"io_read_bytes\": 1234567890123456789"},
                 std::string{"\"io_write_bytes\": 4294967296"},
                 std::string{"\"priority\": -2"},
                 std::string{"\"io_read_bytes\": null"},
                 std::string{"\"io_write_bytes\": null"},
             }) {
            EXPECT_TRUE(output.contains(entry)) << entry << '\n' << output;
        }
    }
}

TEST(OutputTest, EveryColumnShowsItsOwnValue) {
    const auto ticksPerSecond = ProcessAnalyzer::getSystemClockTicksPerSecond().value();
    const auto hz = static_cast<double>(ticksPerSecond);
    constexpr pid_t ppid = 56;
    constexpr long long readBytes = 512;
    constexpr long long writeBytes = 640;
    constexpr unsigned long long rchar = 111;
    constexpr unsigned long long wchar = 222;
    constexpr unsigned long long syscr = 333;
    constexpr unsigned long long syscw = 444;
    constexpr unsigned long long cancelledWriteBytes = 777;
    constexpr int priority = 16;
    constexpr int niceValue = -4;
    constexpr unsigned long long bootTime = 1234567800;
    constexpr unsigned long long startOffsetSeconds = 90;
    const auto startTicks = (startOffsetSeconds * static_cast<unsigned long long>(ticksPerSecond)) + 1;
    constexpr auto startTime = static_cast<long long>(bootTime + startOffsetSeconds);
    constexpr unsigned long long userTicks = 4;
    constexpr unsigned long long kernelTicks = 2;

    MockProc mockProc{"every_column"};
    mockProc.createSystemStat({.btime = bootTime});
    mockProc.buildProcess(kPid)
        .withName("bash")
        .withParent(ppid)
        .withStat({
            .pid = kPid,
            .comm = "bash",
            .state = 'S',
            .ppid = ppid,
            .utime = userTicks,
            .stime = kernelTicks,
            .priority = priority,
            .nice = niceValue,
            .starttime = startTicks,
        })
        .withStatusField("Uid", "1000\t1001\t1002\t1003")
        .withStatusField("VmRSS", "2048 kB")
        .withStatusField("VmSize", "4096 kB")
        .withStatusField("VmSwap", "1536 kB")
        .withStatusField("Threads", "3")
        .withCmdline({"bash", "-c", "true"})
        .withExe("/bin/bash")
        .withCwd("/home/alice")
        .withIoStats({
            .rchar = rchar,
            .wchar = wchar,
            .syscr = syscr,
            .syscw = syscw,
            .readBytes = readBytes,
            .writeBytes = writeBytes,
            .cancelledWriteBytes = cancelledWriteBytes,
        })
        .create();

    const auto info = ProcessAnalyzer(mockProc.getPath()).getProcessDetails(kPid).value();
    const auto age = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()) - startTime;
    EXPECT_LE(info.elapsedSeconds, age);
    EXPECT_GE(info.elapsedSeconds, age - 60); // a busy machine can take its time between the two readings
    const std::string elapsedText = utils::formatElapsedTime(info.elapsedSeconds).value();

    const std::string totalSec = std::format("{:.2f}", static_cast<double>(userTicks + kernelTicks) / hz);
    const std::string userSec = std::format("{:.2f}", static_cast<double>(userTicks) / hz);
    const std::string kernelSec = std::format("{:.2f}", static_cast<double>(kernelTicks) / hz);
    std::map<std::string_view, std::string> expectedByColumn{
        {"pid", R"("pid": 1234)"},
        {"ppid", R"("ppid": 56)"},
        {"uid", R"("uid": 1000)"},
        {"user", R"("user": "alice")"},
        {"name", R"("name": "bash")"},
        {"state", R"("state": "S")"},
        {"rss", R"("rss_kb": 2048)"},
        {"vm", R"("vm_kb": 4096)"},
        {"swap", R"("swap_kb": 1536)"},
        {"threads", R"("threads": 3)"},
        {"cmdline", R"("cmdline": "bash -c true")"},
        {"start-time", R"("start_time": "2009-02-13T23:31:30Z")"},
        {"start-ticks", std::format(R"("start_ticks": {})", startTicks)},
        {"elapsed-time", std::format(R"("elapsed_time_seconds": {})", info.elapsedSeconds)},
        {"exec-path", R"("exec_path": "/bin/bash")"},
        {"nice", R"("nice": -4)"},
        {"cwd", R"("cwd": "/home/alice")"},
        {"cpu-time", std::format(R"("cpu_time_seconds": {})", totalSec)},
        {"cpu-user-time", std::format(R"("cpu_user_time_seconds": {})", userSec)},
        {"cpu-kernel-time", std::format(R"("cpu_kernel_time_seconds": {})", kernelSec)},
        {"io-read", R"("io_read_bytes": 512)"},
        {"io-write", R"("io_write_bytes": 640)"},
        {"priority", R"("priority": 16)"},
    };
    std::vector<std::string> columns;
    std::vector<std::string> expectedPairs;
    for (const auto name : columnNames()) {
        EXPECT_TRUE(isColumn(name)) << name;
        columns.emplace_back(name);
        const auto expected = expectedByColumn.find(name);
        ASSERT_NE(expected, expectedByColumn.end()) << "No expected value for column '" << name << "'";
        expectedPairs.push_back(expected->second);
        expectedByColumn.erase(expected);
    }
    EXPECT_TRUE(expectedByColumn.empty());
    EXPECT_FALSE(isColumn("resident"));

    testing::internal::CaptureStdout();
    printProcessNdjson({info}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "{" + utils::join(expectedPairs, ", ") + "}\n");

    testing::internal::CaptureStdout();
    printProcessJson({info}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "[\n  {\n    " + utils::join(expectedPairs, ",\n    ") + "\n  }\n]\n");

    testing::internal::CaptureStdout();
    printProcessCsv({info}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              std::format(
                  "pid,ppid,uid,user,name,state,rss_kb,vm_kb,swap_kb,threads,cmdline,start_time,start_ticks,"
                  "elapsed_time_seconds,exec_path,nice,cwd,cpu_time_seconds,cpu_user_time_seconds,cpu_kernel_time_seconds,"
                  "io_read_bytes,io_write_bytes,priority\n"
                  "1234,56,1000,alice,bash,S,2048,4096,1536,3,bash -c true,2009-02-13T23:31:30Z,{},{},/bin/bash,-4,"
                  "/home/alice,{},{},{},512,640,16\n",
                  startTicks, info.elapsedSeconds, totalSec, userSec, kernelSec));

    testing::internal::CaptureStdout();
    printProcessTable({info}, columns, false);
    const auto table = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(table.starts_with(
        "PID      PPID     UID        USER            NAME                      STATE        RSS(KB)    VM(KB)     "
        "SWAP(KB)   THREADS  CMDLINE                                  START-TIME (UTC)       START-TICKS  ELAPSED-TIME     "
        "EXEC-PATH                      NICE   CWD                            CPU-TIME(S) CPU-USER-TIME(S) "
        "CPU-KERNEL-TIME(S) IO-READ(B)       IO-WRITE(B)      PRIORITY")) << table;
    EXPECT_TRUE(table.ends_with(std::format(
        "\n1234     56       1000       alice           bash                      S            2048       4096       1536       3        "
        "bash -c true                             2009-02-13 23:31:30    {:<12} {:<16} "
        "/bin/bash                      -4     /home/alice                    {:<11} {:<16} "
        "{:<18} 512              640              16\n",
        startTicks, elapsedText, totalSec, userSec, kernelSec))) << table;

    testing::internal::CaptureStdout();
    printVerticalProcessDetails(info);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              std::format(
                  "PID:               1234\n"
                  "PPID:              56\n"
                  "UID:               1000\n"
                  "User:              alice\n"
                  "Name:              bash\n"
                  "State:             S\n"
                  "Nice Value:        -4\n"
                  "RSS Memory:        2048 KB\n"
                  "Virtual Memory:    4096 KB\n"
                  "Swap Memory:       1536 KB\n"
                  "Threads:           3\n"
                  "Start Time (UTC):  2009-02-13 23:31:30\n"
                  "Elapsed Time:      {}\n"
                  "Executable Path:   /bin/bash\n"
                  "Working Directory: /home/alice\n"
                  "CPU User Time:     {} s\n"
                  "CPU Kernel Time:   {} s\n"
                  "IO Read:           512 B\n"
                  "IO Write:          640 B\n"
                  "Command:           bash -c true\n",
                  elapsedText, userSec, kernelSec));
}

TEST(OutputTest, DiskTableShowsAvailableSpaceAndFitsLongNames) {
    constexpr unsigned long long kib = 1024ULL;
    constexpr unsigned long long mib = 1024ULL * kib;
    constexpr unsigned long long gib = 1024ULL * mib;
    constexpr unsigned long long halfMibKib = 512;
    const MountPointInfo root{
        .mountPoint = "/", .filesystemType = "ext4", .mountSource = "/dev/mapper/root",
        .totalSpaceBytes = 4 * gib, .freeSpaceBytes = 2 * gib, .availableSpaceBytes = 3 * gib / 2,
    };
    const MountPointInfo backup{
        .mountPoint = "/run/media/alice/Yedek\n2026", .filesystemType = "vfat", .mountSource = "/dev/disk/by-label/yedek",
        .totalSpaceBytes = 1024 * gib, .freeSpaceBytes = gib, .availableSpaceBytes = 0,
    };
    const MountPointInfo small{
        .mountPoint = "/boot/efi", .filesystemType = "vfat", .mountSource = "/dev/sda1",
        .totalSpaceBytes = 1023 * mib,
        .freeSpaceBytes = 97 * mib,
        .availableSpaceBytes = halfMibKib * kib,
    };

    std::ostringstream table;
    printDiskTable({root, backup, small}, table);
    EXPECT_EQ(table.view(),
              "     Total       Free      Avail Mount Point                  Device\n"
              "--------------------------------------------------------------------------------------\n"
              "   4.0 GiB    2.0 GiB    1.5 GiB /                            /dev/mapper/root\n"
              "1024.0 GiB    1.0 GiB    0.0 MiB /run/media/alice/Yedek\\n2026 /dev/disk/by-label/yedek\n"
              "1023.0 MiB   97.0 MiB    0.5 MiB /boot/efi                    /dev/sda1\n");

    // A window that is too small for the names still shows every size.
    constexpr std::size_t rows = 5;
    constexpr std::size_t columns = 40;
    EXPECT_EQ(fitReport("Disks\n" + table.str(), rows, columns),
              "Disks\n"
              "     Total       Free      Avail Mount ~\n"
              "   4.0 GiB    2.0 GiB    1.5 GiB /     ~\n"
              "1024.0 GiB    1.0 GiB    0.0 MiB /run/m~\n"
              "1023.0 MiB   97.0 MiB    0.5 MiB /boot/~\n");

    auto external = backup;
    external.mountPoint = "/run/media/alice/Резервная-копия";
    external.mountSource = "/dev/disk/by-label/备份";
    table.str("");
    printDiskTable({external, small}, table);
    constexpr std::size_t ruleWidth = 33 + 32 + 1 + 23;
    EXPECT_TRUE(table.view().contains("\n" + std::string(ruleWidth, '-') + "\n")) << table.view();
    const auto frame = fitReport("Disks\n" + table.str(), rows, 80);
    EXPECT_TRUE(frame.ends_with(" /dev/sda1\n")) << frame;

    const MountPointInfo data{
        .mountPoint = "/data", .filesystemType = "xfs", .mountSource = "/dev/sdb1",
        .totalSpaceBytes = 1'000'000 * gib, .freeSpaceBytes = 100'000 * gib, .availableSpaceBytes = 10'000 * gib,
    };
    table.str("");
    printDiskTable({root, data}, table);
    EXPECT_EQ(table.view(),
              "        Total          Free         Avail Mount Point              Device\n"
              "---------------------------------------------------------------------------------------\n"
              "      4.0 GiB       2.0 GiB       1.5 GiB /                        /dev/mapper/root\n"
              "1000000.0 GiB  100000.0 GiB   10000.0 GiB /data                    /dev/sdb1\n");
}

TEST(OutputTest, DefaultColumnsFullDetails) {
    const auto cols = getDefaultColumnsForTable(true);
    const std::vector<std::string> expected = {
        "pid", "user", "name", "state", "rss", "vm", "threads", "cmdline",
    };
    EXPECT_EQ(cols, expected);
}

TEST(OutputTest, DefaultColumnsBrief) {
    const auto cols = getDefaultColumnsForTable(false);
    const std::vector<std::string> expected = {"pid", "user", "name", "state", "rss"};
    EXPECT_EQ(cols, expected);
}

TEST(JsonEscapeTest, PrintableAsciiPassesThrough) {
    EXPECT_EQ(jsonEscape("hello world/123"), "hello world/123");
    EXPECT_EQ(jsonEscape(""), "");
}

TEST(JsonEscapeTest, QuoteAndBackslashEscaped) {
    EXPECT_EQ(jsonEscape("a\"b"), "a\\\"b");
    EXPECT_EQ(jsonEscape("a\\b"), "a\\\\b");
}

TEST(JsonEscapeTest, ShortControlEscapes) {
    EXPECT_EQ(jsonEscape("\b\f\n\r\t"), "\\b\\f\\n\\r\\t");
}

TEST(JsonEscapeTest, LowControlBytesUseUnicodeEscape) {
    EXPECT_EQ(jsonEscape(std::string(1, '\x01')), "\\u0001");
    EXPECT_EQ(jsonEscape(std::string(1, '\x1f')), "\\u001f");
}

TEST(JsonEscapeTest, ControlsAndLineEndsOutsideAsciiAreEscaped) {
    EXPECT_EQ(jsonEscape("a\u0085b\u2028c\u2029d"), "a\\u0085b\\u2028c\\u2029d");
    EXPECT_EQ(jsonEscape("~\x7f\u0080\u009b\u009f"), "~\\u007f\\u0080\\u009b\\u009f");
    EXPECT_EQ(jsonEscape("\u00a0\u2027\u202a"), "\u00a0\u2027\u202a");
}

namespace {
ProcessInfo makeNode(pid_t pid, pid_t ppid, std::string name) {
    ProcessInfo info;
    info.pid = pid;
    info.ppid = ppid;
    info.name = std::move(name);
    return info;
}
} // namespace

// The forest view nests children under their parent by ppid, indenting each
// level by two spaces, so a parent/child/grandchild chain renders as a tree.
TEST(OutputTest, ForestNestsChildrenUnderParents) {
    const std::vector<ProcessInfo> procs = {
        makeNode(100, 1, "init-child"),
        makeNode(200, 100, "child"),
        makeNode(300, 200, "grandchild"),
    };
    testing::internal::CaptureStdout();
    printProcessForest(procs, /*noTruncateCmdline=*/false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "100 init-child\n  200 child\n    300 grandchild\n");
}

TEST(OutputTest, ForestShowsSelectedColumnsBeforeTheName) {
    MockProc mockProc{"tree_columns"};
    mockProc.buildProcess(parentPid).withName("parent").withStatusField("Uid", "100 100 100 100")
        .withStatusField("VmRSS", "120 kB").create();
    mockProc.buildProcess(workerPid).withName("worker").withParent(parentPid).withStatusField("Uid", "100 100 100 100")
        .withStatusField("VmRSS", "300 kB").create();
    const auto check = [&](std::vector<std::string> words, std::string_view expected) {
        SCOPED_TRACE(testing::PrintToString(words));
        words.insert(words.end(), {"-o", "tree", "--sort-by", "rss", "--sort-order", "desc"});
        const auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(commandOutput(mockProc.getPath(), *parsed), expected);
    };
    constexpr std::string_view table =
        "RSS(KB)    PID      NAME\n"
        "---------- -------- -------------------------\n"
        "120        100      parent\n"
        "300        200        worker\n";
    check({"list", "--columns", "rss,pid"}, table);
    check({"name", "e", "--columns", "rss,name,pid"}, table);
    check({"user", "alice", "--columns", "name,rss,pid"}, table);
    check({"list", "--columns", "name"}, "NAME\n-------------------------\nparent\n  worker\n");
    check({"list", "--columns", "pid", "--no-truncate-cmdline"},
          "PID      NAME\n-------- -------------------------\n"
          "100      parent  parent\n200        worker  worker\n");

    mockProc.buildProcess(300).withName("cycleA").withParent(301).withStatusField("VmRSS", "40 kB").create();
    mockProc.buildProcess(301).withName("cycleB").withParent(300).withStatusField("VmRSS", "50 kB").create();
    check({"list", "--columns", "rss,pid"},
          std::string(table) +
          "50         301      cycleB\n"
          "40         300        cycleA\n");
}

// A process whose ppid is not in the displayed set roots its own subtree, and a
// ppid cycle is still printed (never silently dropped) and terminates.
TEST(OutputTest, ForestPrintsCycleNodesAndMultipleRoots) {
    const std::vector<ProcessInfo> procs = {
        makeNode(10, 999, "rootA"),   // parent 999 not present -> root
        makeNode(20, 999, "rootB"),   // parent 999 not present -> root
        makeNode(30, 31, "cycleA"),   // 30 <-> 31 form a cycle
        makeNode(31, 30, "cycleB"),
    };
    testing::internal::CaptureStdout();
    printProcessForest(procs, /*noTruncateCmdline=*/false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "10 rootA\n20 rootB\n30 cycleA\n  31 cycleB\n");
}

// With --no-truncate-cmdline the forest appends each process's full command
// line after its name.
TEST(OutputTest, ForestShowsCmdlineWhenNoTruncate) {
    constexpr pid_t kForestPid = 100;
    constexpr pid_t kForestPpid = 1;
    ProcessInfo proc = makeNode(kForestPid, kForestPpid, "bash");
    proc.cmdline = "bash -c 'sleep 1000'";
    testing::internal::CaptureStdout();
    printProcessForest({proc}, /*noTruncateCmdline=*/true);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("100 bash"), std::string::npos);
    EXPECT_NE(out.find("bash -c 'sleep 1000'"), std::string::npos);

    const std::string arguments(60, 'x');
    proc.cmdline = arguments + "\tend";
    proc.name = "sh\nell";
    const auto row = "\n" + std::string(39, 'x') + "~ sh\\nell";
    for (const auto& [full, ending] : {std::pair{false, row + "\n"}, std::pair{true, std::format("{}  {}\\tend\n", row, arguments)}}) {
        testing::internal::CaptureStdout();
        printProcessForest({proc}, full, {"cmdline"});
        const auto table = testing::internal::GetCapturedStdout();
        EXPECT_TRUE(table.ends_with(ending)) << table;
    }
}

// An empty process set renders nothing rather than crashing.
TEST(OutputTest, ForestEmptyInputProducesNoOutput) {
    testing::internal::CaptureStdout();
    printProcessForest({}, /*noTruncateCmdline=*/false);
    printProcessForest({}, /*noTruncateCmdline=*/false, {"pid"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(out.empty());
}

// NDJSON emits one compact JSON object per process per line with no enclosing
// array, so streaming consumers can parse it line by line.
TEST(OutputTest, NdjsonEmitsOneObjectPerLineNoArray) {
    const std::vector<ProcessInfo> procs = {
        makeNode(100, 1, "alpha"),
        makeNode(200, 1, "beta"),
    };
    testing::internal::CaptureStdout();
    printProcessNdjson(procs, {"pid", "name"});
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out.find('['), std::string::npos);          // no enclosing array
    ASSERT_FALSE(out.empty());
    EXPECT_EQ(out.front(), '{');                           // first line is an object
    EXPECT_EQ(out.back(), '\n');                           // trailing newline
    EXPECT_NE(out.find("}\n{"), std::string::npos);        // two objects, one per line
    EXPECT_NE(out.find("\"name\": \"alpha\""), std::string::npos);
    EXPECT_NE(out.find("\"name\": \"beta\""), std::string::npos);
}

// --- OutputFieldTest: raw single-field scalar output (--field NAME) ---

// A numeric field prints one raw value per process per line, nothing else.
TEST(OutputFieldTest, EmitsOneRawValuePerLine) {
    const std::vector<ProcessInfo> procs = {
        makeNode(100, 1, "alpha"),
        makeNode(200, 1, "beta"),
    };
    testing::internal::CaptureStdout();
    printProcessField(procs, "pid");
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "100\n200\n");
}

TEST(OutputFieldTest, SortFieldsPreserveWideTotalsAndDistinguishZeroFromUnknown) {
    const auto hz = static_cast<unsigned long long>(ProcessAnalyzer::getSystemClockTicksPerSecond().value());
    constexpr long long startTime = 1798500180; // 2026-12-28T23:23:00Z
    constexpr long long elapsed = 93784;
    constexpr unsigned long long hundredthsScale = 100;
    auto known = makeProcess();
    known.startTimeKnown = true;
    known.startTimeUnix = startTime;
    known.elapsedSeconds = elapsed;
    known.cpuUserTimeTicks = std::numeric_limits<long long>::max();
    known.cpuKernelTimeTicks = 1;
    known.swapKnown = true;
    known.ioAvailable = true;
    known.ioWriteBytes = 2;
    known.priority = -3;
    ProcessInfo unknown;
    unknown.uidKnown = true;
    const std::vector<ProcessInfo> records{known, unknown};

    constexpr auto maxSigned = static_cast<unsigned long long>(std::numeric_limits<long long>::max());
    const std::string totalWide =
        hz == hundredthsScale ? "92233720368547758.08"
                              : std::format("{}.{:02}", (maxSigned + 1) / hz, ((maxSigned + 1) % hz) * hundredthsScale / hz);
    const std::string userWide =
        hz == hundredthsScale ? "92233720368547758.07"
                              : std::format("{}.{:02}", maxSigned / hz, (maxSigned % hz) * hundredthsScale / hz);
    const std::string kernelOne = std::format("{:.2f}", 1.0 / static_cast<double>(hz));

    for (const auto& [field, expected] : std::array{
             std::pair{"start-time", std::string{"2026-12-28T23:23:00Z\nN/A\n"}},
             std::pair{"elapsed-time", std::string{"93784\nN/A\n"}},
             std::pair{"swap", std::string{"0\nN/A\n"}},
             std::pair{"cpu-time", totalWide + "\n0.00\n"},
             std::pair{"cpu-user-time", userWide + "\n0.00\n"},
             std::pair{"cpu-kernel-time", kernelOne + "\n0.00\n"},
             std::pair{"io-read", std::string{"0\nN/A\n"}},
             std::pair{"io-write", std::string{"2\nN/A\n"}},
             std::pair{"priority", std::string{"-3\n0\n"}},
         }) {
        testing::internal::CaptureStdout();
        printProcessField(records, field);
        EXPECT_EQ(testing::internal::GetCapturedStdout(), expected) << field;
    }
}

// A string field is emitted verbatim — no quoting, braces, or delimiters — so
// it pipes cleanly into a shell loop.
TEST(OutputFieldTest, EmitsStringFieldWithoutQuotesOrBraces) {
    const std::vector<ProcessInfo> procs = {
        makeNode(100, 1, "alpha"),
        makeNode(200, 1, "beta"),
    };
    testing::internal::CaptureStdout();
    printProcessField(procs, "name");
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "alpha\nbeta\n");
    EXPECT_EQ(out.find('"'), std::string::npos);
    EXPECT_EQ(out.find('{'), std::string::npos);
    EXPECT_EQ(out.find(','), std::string::npos);
}

TEST(OutputFieldTest, KeepsRowsForEmptyCommandLines) {
    auto tool = makeNode(2, 1, "tool");
    tool.cmdline = "tool --test";

    testing::internal::CaptureStdout();
    printProcessField({makeNode(1, 0, "first"), tool, makeNode(3, 1, "last")}, "cmdline");
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "\ntool --test\n\n");
}

// An empty process set emits nothing (not even a "no processes" notice), so an
// empty result is an empty stream for the consumer.
TEST(OutputFieldTest, EmptySetEmitsNothing) {
    testing::internal::CaptureStdout();
    printProcessField({}, "pid");
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(out.empty());
}

// --field accepts a known field name and rejects an unknown one (or a missing
// argument) at parse time, so the std::unreachable in columnSpec() is safe.
TEST(OutputFieldTest, ParseAcceptsValidFieldRejectsUnknown) {
    const auto ok = parseCommand({"list", "--field", "pid"});
    ASSERT_TRUE(ok);
    ASSERT_TRUE(ok->singleField.has_value());
    EXPECT_EQ(*ok->singleField, "pid");

    EXPECT_FALSE(parseCommand({"list", "--field", "bogus"}));
    EXPECT_FALSE(parseCommand({"list", "--field"}));
}

// Raw scalar mode is deliberately unescaped (unlike JSON, which escapes control
// characters): the bytes pass through verbatim so the consumer sees the real
// value. This pins that contract.
TEST(OutputFieldTest, EmitsRawUnescapedValues) {
    ProcessInfo p = makeNode(1, 0, "a\tb");
    testing::internal::CaptureStdout();
    printProcessField({p}, "name");
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "a\tb\n");
    EXPECT_NE(out.find('\t'), std::string::npos);   // a raw tab byte, not "\\t"
    EXPECT_EQ(out.find("\\t"), std::string::npos);  // never the JSON-style escape
}

// --field threads through the show/pid detail commands, not only list.
TEST(OutputFieldTest, ParsesFieldForShowCommand) {
    const auto parsed = parseCommand({"show", "--pid", "1234", "--field", "name"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "show");
    ASSERT_TRUE(parsed->pid.has_value());
    EXPECT_EQ(*parsed->pid, 1234);
    ASSERT_TRUE(parsed->singleField.has_value());
    EXPECT_EQ(*parsed->singleField, "name");
}

// A representative sample of field types — int, string, long long, long — all
// parse, so the whole column vocabulary is reachable via --field.
TEST(OutputFieldTest, AcceptsDiverseFieldTypes) {
    for (const std::string field : {"ppid", "user", "rss", "threads", "vm", "nice"}) {
        const auto parsed = parseCommand({"list", "--field", field});
        ASSERT_TRUE(parsed) << field;
        ASSERT_TRUE(parsed->singleField.has_value()) << field;
        EXPECT_EQ(*parsed->singleField, field);
    }
}

TEST(OutputTest, EscapeForTerminalEscapesControlsC1AndInvalidUtf8) {
    constexpr std::size_t rawControlCount = 7;
    EXPECT_EQ(escapeForTerminal("plain text\\path"), "plain text\\path");
    EXPECT_EQ(escapeForTerminal("a\nb\tc\rd"), "a\\nb\\tc\\rd");
    EXPECT_EQ(escapeForTerminal("\x1b[31mred\x1b[0m"), "\\x1b[31mred\\x1b[0m");
    EXPECT_EQ(escapeForTerminal(std::string_view("\x00\x01\x08\x0b\x0c\x1f\x7f", rawControlCount)),
              "\\x00\\x01\\x08\\x0b\\x0c\\x1f\\x7f");
    EXPECT_EQ(escapeForTerminal("\x80\x9b\x9f"), "\\x80\\x9b\\x9f");
    EXPECT_EQ(escapeForTerminal("\xC2\x80\xC2\x9B\xC2\x9F"), "\\xc2\\x80\\xc2\\x9b\\xc2\\x9f");
    EXPECT_EQ(escapeForTerminal("\xC2\xA0" "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"),
              "\xC2\xA0" "caf\xC3\xA9 \xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E");
    EXPECT_EQ(escapeForTerminal("a\xFF\xE2\x82!\xC2\xA2"), "a\\xff\\xe2\\x82!\xC2\xA2");

    constexpr std::array cases{
        std::pair{"\u061c", R"(\xd8\x9c)"},
        std::pair{"\u200e", R"(\xe2\x80\x8e)"},
        std::pair{"\u200f", R"(\xe2\x80\x8f)"},
        std::pair{"\u2028", R"(\xe2\x80\xa8)"},
        std::pair{"\u2029", R"(\xe2\x80\xa9)"},
        std::pair{"\u202a", R"(\xe2\x80\xaa)"},
        std::pair{"\u202b", R"(\xe2\x80\xab)"},
        std::pair{"\u202c", R"(\xe2\x80\xac)"},
        std::pair{"\u202d", R"(\xe2\x80\xad)"},
        std::pair{"\u202e", R"(\xe2\x80\xae)"},
        std::pair{"\u2066", R"(\xe2\x81\xa6)"},
        std::pair{"\u2067", R"(\xe2\x81\xa7)"},
        std::pair{"\u2068", R"(\xe2\x81\xa8)"},
        std::pair{"\u2069", R"(\xe2\x81\xa9)"},
        std::pair{"👩\u200d💻", "👩\u200d💻"},
        std::pair{"\u2027\u202f", "\u2027\u202f"},
    };
    for (const auto& [text, expected] : cases) {
        EXPECT_EQ(escapeForTerminal(text), expected);
    }
}

TEST(OutputTest, TableKeepsWideNumbersCompleteAndColumnsSeparated) {
    constexpr long long elevenDigitVm = 12345678901LL;
    constexpr long long tenDigitVm = 1234567890LL;
    constexpr long wideThreads = 7;
    constexpr long exactThreads = 9;

    ProcessInfo wide = makeProcess();
    wide.virtualMemoryKB = elevenDigitVm;
    wide.threadCount = wideThreads;

    ProcessInfo exact = makeProcess();
    exact.pid = kPid + 1;
    exact.virtualMemoryKB = tenDigitVm;
    exact.threadCount = exactThreads;

    testing::internal::CaptureStdout();
    printProcessTable({wide, exact}, {"vm", "threads"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("12345678901 7"), std::string::npos) << out;
    EXPECT_EQ(out.find("123456789~"), std::string::npos) << out;
    EXPECT_NE(out.find("1234567890 9"), std::string::npos) << out;
    EXPECT_EQ(out.find("12345678909"), std::string::npos) << out;
}

TEST(OutputTest, TableShowsLongElapsedTimesCompletely) {
    constexpr long long hundredDaysPlus = (100LL * 86400) + (12LL * 3600) + (34LL * 60) + 56;
    ProcessInfo info = makeProcess();
    info.startTimeKnown = true;
    info.elapsedSeconds = hundredDaysPlus;

    testing::internal::CaptureStdout();
    printProcessTable({info}, {"pid", "elapsed-time", "name"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(out.contains("100d 12h 34m 56s bash")) << out;
}

TEST(OutputTest, TableSeparatesUntruncatedCmdlineFromNextColumn) {
    constexpr std::size_t longArgLen = 500;
    ProcessInfo info = makeProcess();
    info.cmdline = "cmd --flag=" + std::string(longArgLen, 'x');
    const std::string prefix(39, 'a');
    ProcessInfo padded = makeProcess();
    padded.cmdline = prefix;
    constexpr int manyMarks = 1000;
    for (int i = 0; i < manyMarks; ++i) padded.cmdline += "\u0301";
    ProcessInfo wide = makeProcess();
    wide.cmdline = prefix + "网";

    testing::internal::CaptureStdout();
    printProcessTable({info, padded, wide}, {"cmdline", "pid"}, /*noTruncateCmdline=*/true);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find(info.cmdline + " 1234"), std::string::npos) << out;
    EXPECT_TRUE(out.contains(padded.cmdline + "  1234")) << out;
    EXPECT_TRUE(out.contains(wide.cmdline + " 1234")) << out;
}

TEST(OutputTest, TablePadsAndTruncatesUtf8ByDisplayWidth) {
    constexpr std::size_t width = 7;
    constexpr std::size_t widthWithPid = width + 1 + 8;
    for (const auto& [text, columns] : {std::pair{"सीता", 4}, {"किरण", 4}, {"e\u0301", 1},
                                       {"网", 2}, {"👩‍💻", 4}, {"\u0378", 1}}) {
        SCOPED_TRACE(text);
        EXPECT_EQ(displayWidth(text), columns);
        auto info = makeProcess();
        info.cmdline = text;
        EXPECT_EQ(topTableFields({"cmdline", "pid"}, widthWithPid, &info),
                  "  " + info.cmdline + std::string(width - columns, ' ') + " 1234");
        const auto prefix = std::string(width - 1 - columns, 'a') + text;
        info.cmdline = prefix + "xy";
        EXPECT_EQ(topTableFields({"cmdline"}, width, &info), "  " + prefix + "~");
    }
    auto invalid = makeProcess();
    invalid.cmdline = "caf\xE9 --verbose";
    EXPECT_EQ(topTableFields({"cmdline"}, width + 2, &invalid), "  caf\\xe9 ~");

    // Without room for it, a command line keeps the width of its heading.
    auto squeezed = makeProcess();
    squeezed.cmdline = "runner --verbose";
    EXPECT_TRUE(topTableFields({"cmdline", "pid"}, 0, &squeezed).starts_with("  runner~ 1234"));

    // Each é takes one column.
    constexpr int nameColWidth = 25;
    constexpr int truncatedChars = nameColWidth - 1;
    std::string exactName;
    for (int i = 0; i < nameColWidth; ++i) {
        exactName += "\xC3\xA9"; // U+00E9 'é'
    }
    std::string longName = exactName + "\xC3\xA9";
    std::string expectedTruncated;
    for (int i = 0; i < truncatedChars; ++i) {
        expectedTruncated += "\xC3\xA9";
    }
    expectedTruncated += '~';

    ProcessInfo p1 = makeProcess();
    p1.name = exactName;
    p1.state = "R";
    ProcessInfo p2 = makeProcess();
    p2.pid = kPid + 1;
    p2.name = longName;
    p2.state = "S";

    // Four-byte characters behind an odd offset, long enough to be shortened before the escape.
    constexpr int manyChars = 60;
    ProcessInfo p3 = makeProcess();
    p3.name = "a";
    p3.state = "T";
    std::string expectedWide = "a";
    for (int i = 0; i < manyChars; ++i) {
        p3.name += "\xF0\x9F\x9A\x80";
        if (i < (truncatedChars - 1) / 2) expectedWide += "\xF0\x9F\x9A\x80";
    }
    // An e with two accents takes five bytes but only one column.
    constexpr int accented = 22;
    ProcessInfo p4 = makeProcess();
    p4.name.clear();
    for (int i = 0; i < accented; ++i) p4.name += "e\u0302\u0301";

    testing::internal::CaptureStdout();
    printProcessTable({p1, p2, p3, p4}, {"name", "state"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find(exactName + " R"), std::string::npos) << out;
    EXPECT_NE(out.find(expectedTruncated + " S"), std::string::npos) << out;
    EXPECT_NE(out.find(expectedWide + "~  T"), std::string::npos) << out;
    EXPECT_TRUE(out.contains(p4.name + std::string(nameColWidth - accented, ' ') + " S")) << out;
}

TEST(OutputTest, CutsMarksWithoutEndButKeepsFlags) {
    constexpr int manyMarks = 60000;
    std::string marks = "a";
    for (int i = 0; i < manyMarks; ++i) marks += "\u0301";
    constexpr std::size_t width = 40;
    constexpr std::size_t pidWidth = 8;
    constexpr std::size_t enough = 1000;
    auto info = makeProcess();
    info.cmdline = marks;
    const auto row = topTableFields({"cmdline", "pid"}, width + 1 + pidWidth, &info);
    EXPECT_LT(row.size(), enough);
    EXPECT_TRUE(row.ends_with("\u0301~" + std::string(width - 2, ' ') + " 1234")) << row;

    const auto frame = fitReport("System\nOS: " + marks + "\n", 2, width);
    EXPECT_LT(frame.size(), enough);
    EXPECT_TRUE(frame.ends_with("\u0301~\n")) << frame;

    // The flag of England takes 28 bytes and two columns, or three with musl, which counts its last character as well.
    const std::string flag = "\U0001F3F4\U000E0067\U000E0062\U000E0065\U000E006E\U000E0067\U000E007F";
    std::string flags;
    for (std::size_t i = 0; i < width / displayWidth(flag); ++i) flags += flag;
    info.cmdline = flags;
    EXPECT_EQ(topTableFields({"cmdline", "pid"}, width + 1 + pidWidth, &info),
              "  " + flags + std::string(width - displayWidth(flags), ' ') + " 1234");
    EXPECT_EQ(fitReport("System\n" + flags + "\n", 2, width), "System\n" + flags + "\n");
}

TEST(OutputTest, DisplayWidthRestoresThreadLocale) {
    const auto before = ::uselocale(nullptr);
    EXPECT_EQ(displayWidth("सीता网"), 6U);
    EXPECT_EQ(::uselocale(nullptr), before);
}

TEST(OutputTest, ForestPreservesInputOrderForRootsAndSiblings) {
    constexpr pid_t rootFirstPid = 300;
    constexpr pid_t rootSecondPid = 100;
    constexpr pid_t childFirstPid = 250;
    constexpr pid_t childSecondPid = 150;
    const std::vector<ProcessInfo> procs = {
        makeNode(rootFirstPid, 1, "root-first"),
        makeNode(rootSecondPid, 1, "root-second"),
        makeNode(childFirstPid, rootSecondPid, "child-first"),
        makeNode(childSecondPid, rootSecondPid, "child-second"),
    };

    testing::internal::CaptureStdout();
    printProcessForest(procs, /*noTruncateCmdline=*/false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "300 root-first\n100 root-second\n  250 child-first\n  150 child-second\n");
}

namespace {
std::size_t countValidUtf8CodePoints(std::string_view text) {
    constexpr unsigned char firstFourByteLead = 0xF0U;
    constexpr unsigned char firstThreeByteLead = 0xE0U;
    constexpr unsigned char firstTwoByteLead = 0xC2U;
    std::size_t count = 0;
    for (std::size_t i = 0; i < text.size(); ++count) {
        const auto byte = static_cast<unsigned char>(text[i]);
        std::size_t len = 1;
        if (byte >= firstFourByteLead) len = 4;
        else if (byte >= firstThreeByteLead) len = 3;
        else if (byte >= firstTwoByteLead) len = 2;
        else EXPECT_LT(byte, 0x80U) << text;
        EXPECT_LE(i + len, text.size()) << text;
        for (std::size_t k = 1; k < len && i + k < text.size(); ++k) {
            const auto cont = static_cast<unsigned char>(text[i + k]);
            EXPECT_GE(cont, 0x80U) << text;
            EXPECT_LE(cont, 0xBFU) << text;
        }
        i += len;
    }
    return count;
}
} // namespace

TEST(OutputTest, FitReportSharesRowsAndJoinsPairsAcrossSizes) {
    constexpr std::size_t kernelPadLen = 120;
    constexpr int coreCount = 16;
    std::ostringstream raw;
    raw << "=== System Information ===\n"
        << "Hostname:           caf\xC3\xA9-host\n"
        << "OS:                 Test Linux\n"
        << "Kernel:             Linux 6.0 " << std::string(kernelPadLen, 'k') << "\n"
        << "Uptime:             1d 2h 3m 4s\n"
        << "\n=== Load Average ===\n"
        << "1 min:              0.25\n"
        << "5 min:              1.5\n"
        << "15 min:             17.75\n"
        << "\n=== CPU Usage (200 ms sample) ===\n"
        << "Total:              37.5%\n"
        << "I/O wait:           12.5%\n"
        << "Steal:              2.5%\n";
    for (int core = 0; core < coreCount; ++core) {
        raw << std::format("Core {:<14} {:.1f}%\n", std::to_string(core) + ":", static_cast<double>(core));
    }
    raw << "\n=== Memory (MiB) ===\n"
        << "Total:              16384\n"
        << "Free:               2048\n"
        << "Available:          8192 (usable by new programs)\n"
        << "Buffers:            512\n"
        << "Cached:             4096\n"
        << "\n=== Disk Usage ===\n"
        << "     Total       Free      Avail Mount Point              Device\n"
        << "------------------------------------------------------------------------------\n"
        << " 400.0 GiB  300.0 GiB  200.0 GiB /                        /dev/sda1\n"
        << "   7.0 GiB    6.0 GiB    5.0 GiB /boot                    /dev/sda2\n"
        << "\n=== Network Interfaces ===\n"
        << "Interface             RX Bytes       TX Bytes     RX Packets     TX Packets\n"
        << "---------------------------------------------------------------------------\n"
        << "lo                         101            105            102            106\n"
        << "eth0                       201            205            202            206\n"
        << "\n=== Network Interface Rates (200 ms sample) ===\n"
        << "Interface             RX bytes/s       TX bytes/s\n"
        << "-------------------------------------------------\n"
        << "lo                           302              303\n"
        << "eth0                         401              402\n"
        << "\n=== Disk I/O Stats ===\n"
        << "Device                  Reads         Writes     Rd Sectors     Wr Sectors\n"
        << "--------------------------------------------------------------------------\n"
        << "sda                       501            505            503            507\n"
        << "sdb                       601            605            603            607\n"
        << "sdc                       701            705            703            707\n"
        << "sdd                       801            805            803            807\n"
        << "\n=== Disk I/O Rates (200 ms sample) ===\n"
        << "Device                Reads/s       Writes/s\n"
        << "--------------------------------------------\n"
        << "sda                     701.2          702.2\n"
        << "sdb                     801.0          802.0\n"
        << "\n=== System Activity ===\n"
        << "Context Switches:   903\n"
        << "Interrupts:         901\n"
        << "Forks:              904\n"
        << "\n=== System Activity Rates (200 ms sample) ===\n"
        << "Context Switches/s: 905.2\n"
        << "Interrupts/s:       906.2\n"
        << "Forks/s:            907.2\n";
    const std::string report = raw.str();

    for (const std::size_t rows : {std::size_t{24}, std::size_t{40}, std::size_t{100}}) {
        for (const std::size_t cols : {std::size_t{40}, std::size_t{80}, std::size_t{200}}) {
            SCOPED_TRACE(std::format("{}x{}", rows, cols));
            const std::string fitted = fitReport(report, rows, cols);
            EXPECT_FALSE(fitted.empty());
            EXPECT_FALSE(fitted.starts_with('\n'));
            EXPECT_FALSE(fitted.contains("\n\n"));
            EXPECT_EQ(fitted.back(), '\n');

            std::vector<std::string> lines;
            std::istringstream iss(fitted);
            for (std::string line; std::getline(iss, line);) {
                EXPECT_LE(countValidUtf8CodePoints(line), cols) << line;
                EXPECT_FALSE(line.find_first_not_of('-') == std::string::npos) << line;
                lines.push_back(std::move(line));
            }
            EXPECT_LE(lines.size(), rows);
            // No table header may appear without a data row immediately after it.
            for (std::size_t i = 0; i < lines.size(); ++i) {
                if (lines[i].starts_with("Device ") || lines[i].starts_with("Interface ")) {
                    ASSERT_LT(i + 1, lines.size()) << fitted;
                    EXPECT_FALSE(lines[i + 1].starts_with("=== ")) << fitted;
                }
            }
            for (const auto* heading : {
                     "=== System Information ===", "=== Load Average ===", "=== CPU Usage",
                     "=== Memory (MiB) ===", "=== Disk Usage ===", "=== Network Interfaces ===",
                     "=== Network Interface Rates", "=== Disk I/O Stats ===", "=== Disk I/O Rates",
                     "=== System Activity ===", "=== System Activity Rates",
                 }) {
                EXPECT_TRUE(fitted.contains(heading)) << heading << '\n' << fitted;
            }
        }
    }

    const std::string at24x80 = fitReport(report, 24, 80);
    EXPECT_EQ(std::ranges::count(at24x80, '\n'), 24);
    EXPECT_TRUE(at24x80.contains("Hostname: caf\xC3\xA9-host  OS: Test Linux\n")) << at24x80;
    EXPECT_TRUE(at24x80.contains("1 min: 0.25  5 min: 1.5  15 min: 17.75\n")) << at24x80;
    EXPECT_TRUE(at24x80.contains("Total: 37.5%  I/O wait: 12.5%  Steal: 2.5%  Core 0: 0.0%  Core 1: 1.0%\n")) << at24x80;
    EXPECT_TRUE(at24x80.contains("=== Disk I/O Stats === (+3 lines)\n")) << at24x80;

    const std::string at100x80 = fitReport(report, 100, 80);
    EXPECT_FALSE(at100x80.contains("(+")) << at100x80;
    EXPECT_TRUE(at100x80.contains("Core 15: 15.0%")) << at100x80;
    EXPECT_TRUE(at100x80.contains("~\n")) << at100x80; // 130-char kernel is cut at 80 cols
    // 16 cores plus 3 summary pairs fit in 4 lines at 80 columns instead of 19.
    const auto cpuStart = at100x80.find("=== CPU Usage");
    const auto memStart = at100x80.find("=== Memory");
    ASSERT_NE(cpuStart, std::string::npos);
    ASSERT_NE(memStart, std::string::npos);
    EXPECT_LE(std::ranges::count(at100x80.substr(cpuStart, memStart - cpuStart), '\n'), 5);

    const std::string at100x200 = fitReport(report, 100, 200);
    EXPECT_FALSE(at100x200.contains("(+")) << at100x200;
    EXPECT_FALSE(at100x200.contains('~')) << at100x200;
    EXPECT_TRUE(at100x200.contains(std::string(120, 'k'))) << at100x200;
    EXPECT_TRUE(at100x200.contains("sdd ")) << at100x200;
}

TEST(OutputTest, FitReportKeepsProcessRowsSeparate) {
    const std::string table = "Top\nPID  CMDLINE\n1    a:  b\n2    :abc\n3    x:y\n";
    EXPECT_EQ(fitReport(table, 5, 80, /*processTable=*/true), table);
    EXPECT_EQ(fitReport(table, 4, 80, /*processTable=*/true),
              "Top (+1 line)\nPID  CMDLINE\n1    a:  b\n2    :abc\n");
    EXPECT_EQ(fitReport(table, 2, 80, /*processTable=*/true), "Top (+3 lines)\n");
    EXPECT_EQ(fitReport(table, 0, 80, /*processTable=*/true), "");

    const std::string empty = "Top\nPID  CMDLINE\n";
    EXPECT_EQ(fitReport(empty, 2, 80, /*processTable=*/true), empty);
    EXPECT_EQ(fitReport(empty, 1, 80, /*processTable=*/true), "Top\n");
    EXPECT_EQ(fitReport(empty + "1    job\n", 1, 80, /*processTable=*/true), "Top (+1 line)\n");
}

TEST(OutputTest, FitReportCutsOnlyWhenTextIsLost) {
    const std::string table = "Top\nPID  CMDLINE   \n1    task.py   \n2              \n3    task.pyc  \n";
    EXPECT_EQ(fitReport(table, 5, 12, /*processTable=*/true),
              "Top\nPID  CMDLINE\n1    task.py\n2\n3    task.p~\n");
    EXPECT_EQ(fitReport("System    \nOS:  Linux   \nHostname:    \n", 3, 9),
              "System\nOS: Linux\nHostname:\n");
    // The number of hidden lines stays when the heading is too long.
    EXPECT_EQ(fitReport("=== System Information ===\nOS:  Linux\nHostname:  example\n", 1, 24), "=== System I (+2 lines)~\n");
}

TEST(OutputTest, FitReportHandlesCompleteFitShortWindowTablePairingAndUtf8) {
    // A small report that fits completely keeps every part without omissions or cuts.
    const std::string small =
        "=== Load Average ===\n"
        "1 min:              0.25\n"
        "5 min:              1.5\n"
        "\n=== Disk I/O Stats ===\n"
        "Device         Reads\n"
        "--------------------\n"
        "sda              501\n";
    EXPECT_EQ(fitReport(small, 24, 80),
              "=== Load Average ===\n"
              "1 min: 0.25  5 min: 1.5\n"
              "=== Disk I/O Stats ===\n"
              "Device         Reads\n"
              "sda              501\n");

    // Table header counts only together with its first row.
    const std::string paired =
        "=== System Information ===\n"
        "Hostname:           alpha\n"
        "Kernel:             " + std::string(30, 'x') + "\n"
        "\n=== Disk I/O Stats ===\n"
        "Device   Reads\n"
        "--------------\n"
        "sda          1\n"
        "sdb          2\n";
    EXPECT_EQ(fitReport(paired, 3, 40),
              "=== System Information === (+1 line)\n"
              "Hostname: alpha\n"
              "=== Disk I/O Stats === (+2 lines)\n");
    EXPECT_EQ(fitReport(paired, 4, 40),
              "=== System Information ===\n"
              "Hostname: alpha\n"
              "Kernel: " + std::string(30, 'x') + "\n"
              "=== Disk I/O Stats === (+2 lines)\n");
    EXPECT_EQ(fitReport(paired, 5, 40),
              "=== System Information === (+1 line)\n"
              "Hostname: alpha\n"
              "=== Disk I/O Stats === (+1 line)\n"
              "Device   Reads\n"
              "sda          1\n");

    // Two pairs share a line if it is not longer than the window.
    const std::string pairs = "=== A ===\nK:  1\nL:  2\nM:  3\n";
    EXPECT_EQ(fitReport(pairs, 10, 10), "=== A ===\nK: 1  L: 2\nM: 3\n");
    EXPECT_EQ(fitReport(pairs, 10, 9), "=== A ===\nK: 1\nL: 2\nM: 3\n");

    // Fewer rows than parts shows only the first headings.
    const std::string fiveParts =
        "=== A ===\nK:  1\n\n=== B ===\nK:  2\n\n=== C ===\nK:  3\n\n=== D ===\nK:  4\n\n=== E ===\nK:  5\n";
    EXPECT_EQ(fitReport(fiveParts, 3, 40),
              "=== A === (+1 line)\n"
              "=== B === (+1 line)\n"
              "=== C === (+1 line)\n");
    EXPECT_EQ(fitReport(fiveParts, 0, 40), "");

    // The rocket needs two columns, even if only one is left before the cut.
    const std::string utf8Report =
        "=== UTF-8 ===\n"
        "Name:               \xC3\xA9\xC3\xA9\xF0\x9F\x9A\x80\xC3\xA9\xC3\xA9\n";
    EXPECT_EQ(fitReport(utf8Report, 10, 9),
              "=== UTF-~\n"
              "Name: \xC3\xA9\xC3\xA9~\n");
    EXPECT_EQ(fitReport(utf8Report, 10, 10), "=== UTF-8~\nName: éé~\n");
    EXPECT_EQ(fitReport(utf8Report, 10, 11), "=== UTF-8 ~\nName: éé🚀~\n");
    EXPECT_EQ(fitReport("System\nOS: cafe\u0301OS\n", 2, 9), "System\nOS: cafe\u0301~\n");

    const std::string system = "System\nHostname: dbsrv01\nOS: 银河麒麟高级服务器操作系统\n";
    EXPECT_EQ(fitReport(system, 3, 40), system);
    EXPECT_EQ(fitReport(system, 3, 49), "System\nHostname: dbsrv01  OS: 银河麒麟高级服务器操作系统\n");

    // Leading empty line (when the first system section was unreadable) is ignored.
    EXPECT_EQ(fitReport("\n=== Memory (MiB) ===\nTotal:              5\n", 10, 40),
              "=== Memory (MiB) ===\nTotal: 5\n");
}
