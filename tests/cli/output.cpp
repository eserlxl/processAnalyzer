// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/output.h"
#include "cli/args.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/string.h"
#include "utils/testing_framework.h"
#include "utils/time.h"

#include <array>
#include <chrono>
#include <format>
#include <iostream>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include <span>
#include <optional>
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

    EXPECT_TRUE(out.contains("\n2048       4096 ")) << out;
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
             "Start Time (UTC):  N/A\n", "Elapsed Time:      N/A\n",
             "Executable Path:   N/A\n", "Working Directory: N/A\n",
             "CPU User Time:     0.00 s\n", "CPU Kernel Time:   0.00 s\n",
             "IO Read:           N/A\n", "IO Write:          N/A\n",
             "Command:           \n",
         }) {
        EXPECT_NE(vertical.find(line), std::string::npos) << line << '\n' << vertical;
    }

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

TEST(OutputTest, UnknownOwnerAndPathsAreNullOrNaWhileEmptyCmdlineStaysEmpty) {
    ProcessInfo unknown;
    const std::vector<std::string> columns{"user", "exec-path", "cwd", "cmdline"};

    testing::internal::CaptureStdout();
    printProcessJson({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "[\n  {\n    \"user\": null,\n    \"exec_path\": null,\n    \"cwd\": null,\n    \"cmdline\": \"\"\n  }\n]\n");

    testing::internal::CaptureStdout();
    printProcessNdjson({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "{\"user\": null, \"exec_path\": null, \"cwd\": null, \"cmdline\": \"\"}\n");

    testing::internal::CaptureStdout();
    printProcessCsv({unknown}, columns);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "user,exec_path,cwd,cmdline\nN/A,N/A,N/A,\n");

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
    EXPECT_TRUE(table.ends_with("\nN/A             N/A                            N/A                            "
                                "                                        \n")) << table;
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
    constexpr long long startTime = static_cast<long long>(bootTime + startOffsetSeconds);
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
            .starttime = startOffsetSeconds * static_cast<unsigned long long>(ticksPerSecond),
        })
        .withStatusField("Uid", "1000\t1001\t1002\t1003")
        .withStatusField("VmRSS", "2048 kB")
        .withStatusField("VmSize", "4096 kB")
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
        {"threads", R"("threads": 3)"},
        {"cmdline", R"("cmdline": "bash -c true")"},
        {"start-time", R"("start_time": "2009-02-13T23:31:30Z")"},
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
                  "pid,ppid,uid,user,name,state,rss_kb,vm_kb,threads,cmdline,start_time,elapsed_time_seconds,"
                  "exec_path,nice,cwd,cpu_time_seconds,cpu_user_time_seconds,cpu_kernel_time_seconds,"
                  "io_read_bytes,io_write_bytes,priority\n"
                  "1234,56,1000,alice,bash,S,2048,4096,3,bash -c true,2009-02-13T23:31:30Z,{},/bin/bash,-4,/home/alice,"
                  "{},{},{},512,640,16\n",
                  info.elapsedSeconds, totalSec, userSec, kernelSec));

    testing::internal::CaptureStdout();
    printProcessTable({info}, columns, false);
    const auto table = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(table.starts_with(
        "PID      PPID     UID        USER            NAME                      STATE        RSS(KB)    VM(KB)     "
        "THREADS  CMDLINE                                  START-TIME (UTC)       ELAPSED-TIME     "
        "EXEC-PATH                      NICE   CWD                            CPU-TIME(S) CPU-USER-TIME(S) "
        "CPU-KERNEL-TIME(S) IO-READ(B)       IO-WRITE(B)      PRIORITY")) << table;
    EXPECT_TRUE(table.ends_with(std::format(
        "\n1234     56       1000       alice           bash                      S            2048       4096       3        "
        "bash -c true                             2009-02-13 23:31:30    {:<16} "
        "/bin/bash                      -4     /home/alice                    {:<11} {:<16} "
        "{:<18} 512              640              16      \n",
        elapsedText, totalSec, userSec, kernelSec))) << table;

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
    constexpr unsigned long long aboveThresholdMib = 52;
    constexpr unsigned long long belowThresholdMib = 51;
    constexpr unsigned long long halfMibKib = 512;
    const MountPointInfo root{
        .mountPoint = "/", .filesystemType = "ext4", .device = "/dev/mapper/root",
        .totalSpaceBytes = 4 * gib, .freeSpaceBytes = 2 * gib, .availableSpaceBytes = 3 * gib / 2,
    };
    const MountPointInfo backup{
        .mountPoint = "/run/media/alice/Yedek\n2026", .filesystemType = "vfat", .device = "/dev/disk/by-label/yedek",
        .totalSpaceBytes = 1024 * gib, .freeSpaceBytes = gib, .availableSpaceBytes = 0,
    };
    const MountPointInfo small{
        .mountPoint = "/boot/efi", .filesystemType = "vfat", .device = "/dev/sda1",
        .totalSpaceBytes = aboveThresholdMib * mib,
        .freeSpaceBytes = belowThresholdMib * mib,
        .availableSpaceBytes = halfMibKib * kib,
    };

    testing::internal::CaptureStdout();
    printDiskTable({root, backup, small});
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "Device                   Mount Point                       Total       Free      Avail\n"
              "--------------------------------------------------------------------------------------\n"
              "/dev/mapper/root         /                               4.0 GiB    2.0 GiB    1.5 GiB\n"
              "/dev/disk/by-label/yedek /run/media/alice/Yedek\\n2026 1024.0 GiB    1.0 GiB    0.0 MiB\n"
              "/dev/sda1                /boot/efi                       0.1 GiB   51.0 MiB    0.5 MiB\n");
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
}

// An empty process set renders nothing rather than crashing.
TEST(OutputTest, ForestEmptyInputProducesNoOutput) {
    testing::internal::CaptureStdout();
    printProcessForest({}, /*noTruncateCmdline=*/false);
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

namespace {
// Parse a command line from string args, mirroring main()'s entry contract.
// Mutable copies guard against parseCommandLine touching argv contents.
std::optional<ParsedArguments> parseArgsForField(const std::vector<std::string>& args) {
    std::vector<std::vector<char>> bufs;
    bufs.reserve(args.size());
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (const auto& a : args) {
        bufs.emplace_back(a.begin(), a.end());
        bufs.back().push_back('\0');
        argv.push_back(bufs.back().data());
    }
    return parseCommandLine(static_cast<int>(argv.size()),
                            std::span<char* const>(argv.data(), argv.size()));
}
} // namespace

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
    known.ioAvailable = true;
    known.ioWriteBytes = 2;
    known.priority = -3;
    const std::vector<ProcessInfo> records{known, ProcessInfo{}};

    constexpr unsigned long long maxSigned = static_cast<unsigned long long>(std::numeric_limits<long long>::max());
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
    auto ok = parseArgsForField({"processAnalyzer", "list", "--field", "pid"});
    ASSERT_TRUE(ok.has_value());
    ASSERT_TRUE(ok->singleField.has_value());
    EXPECT_EQ(*ok->singleField, "pid");

    EXPECT_FALSE(parseArgsForField({"processAnalyzer", "list", "--field", "bogus"}).has_value());
    EXPECT_FALSE(parseArgsForField({"processAnalyzer", "list", "--field"}).has_value());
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
    auto parsed = parseArgsForField({"processAnalyzer", "show", "--pid", "1234", "--field", "name"});
    ASSERT_TRUE(parsed.has_value());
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
        auto parsed = parseArgsForField({"processAnalyzer", "list", "--field", field});
        ASSERT_TRUE(parsed.has_value()) << field;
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
    constexpr long long hundredDaysPlus = (100LL * 86400) + (12 * 3600) + (34 * 60) + 56;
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

    testing::internal::CaptureStdout();
    printProcessTable({info}, {"cmdline", "pid"}, /*noTruncateCmdline=*/true);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find(info.cmdline + " 1234"), std::string::npos) << out;
}

TEST(OutputTest, TableTruncatesUtf8OnCodePointBoundaryAndCountsCodePoints) {
    // 25 two-byte UTF-8 code points fit in the 25-column name field without truncation.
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
        if (i < truncatedChars - 1) expectedWide += "\xF0\x9F\x9A\x80";
    }

    testing::internal::CaptureStdout();
    printProcessTable({p1, p2, p3}, {"name", "state"}, false);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find(exactName + " R"), std::string::npos) << out;
    EXPECT_NE(out.find(expectedTruncated + " S"), std::string::npos) << out;
    EXPECT_NE(out.find(expectedWide + "~ T"), std::string::npos) << out;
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
