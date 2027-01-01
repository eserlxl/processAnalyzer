// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

// The commands that measure over time: top, system, summary and show --perf.

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/command_test.h"
#include "cli/commands.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iostream>
#include <new>
#include <optional>
#include <regex>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <vector>

namespace {

class StdoutFdCapture {
public:
    StdoutFdCapture() { testing::internal::CaptureStdout(); }
    // GoogleTest writes the messages of a failed assertion to stdout too.
    ~StdoutFdCapture() {
        const auto text = testing::internal::GetCapturedStdout();
        if (testing::Test::HasFailure()) std::fputs(text.c_str(), stdout);
    }

    StdoutFdCapture(const StdoutFdCapture&) = delete;
    StdoutFdCapture& operator=(const StdoutFdCapture&) = delete;
    StdoutFdCapture(StdoutFdCapture&&) = delete;
    StdoutFdCapture& operator=(StdoutFdCapture&&) = delete;
};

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
    class ReportBuffer : public std::stringbuf {
    public:
        std::optional<std::chrono::steady_clock::time_point> flushed;

        int sync() override {
            if (!flushed && view().starts_with("PID: ")) flushed = std::chrono::steady_clock::now();
            return 0;
        }
    };
    const auto waitsOnce = [&] {
        ReportBuffer out;
        const ScopedCoutBuf redirect(&out);
        const auto start = std::chrono::steady_clock::now();
        EXPECT_EQ(runCommand(args, analyzer), 0);
        const auto elapsed = std::chrono::steady_clock::now() - start;
        EXPECT_GE(elapsed, wait);
        EXPECT_TRUE(out.str().ends_with("Performance (300 ms sample):\n  CPU:         0.0%\n  I/O:         N/A\n"));
        // A reader of a pipe gets the other sections before the sample.
        return out.flushed && *out.flushed - start < wait && elapsed < 2 * wait;
    };
    // A busy machine gets more than one try.
    EXPECT_TRUE(waitsOnce() || waitsOnce() || waitsOnce());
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
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    EXPECT_FALSE(out.str().contains("Performance"));
    EXPECT_EQ(err.str(), "Error reading performance of process 200: Process not found\n");
}

// The first reads of the file get another text. None of them can finish before the file for the next one is in place.
std::jthread serveFirstReads(const fs::path& file, std::string text, int reads = 1, std::function<void()> onLastRead = {}) {
    const auto withLeft = [file](int left) { return file.string() + "." + std::to_string(left); };
    fs::rename(file, withLeft(0));
    for (int left = 1; left <= reads; ++left) {
        EXPECT_EQ(::mkfifo(withLeft(left).c_str(), 0600), 0);
    }
    fs::rename(withLeft(reads), file);
    return std::jthread([=, text = std::move(text), onLastRead = std::move(onLastRead)] {
        for (int left = reads - 1; left >= 0; --left) {
            std::ofstream fifo(file);
            fs::rename(withLeft(left), file);
            if (left == 0 && onLastRead) onLastRead();
            fifo << text;
        }
    });
}

constexpr unsigned long hoursOfTicks = 1'000'000;

TEST_F(UsageSamplingTest, PerfShowsUsage) {
    constexpr unsigned long long read = 1'000'000;
    constexpr unsigned long long written = 5'000'000;
    constexpr MockProc::ProcIoStats before{.readBytes = 1000, .writeBytes = 2000};
    const auto busy = MockProc::ProcStatData{.pid = workerPid, .comm = "worker", .utime = hoursOfTicks};
    mockProc->buildProcess(workerPid).withStat(busy)
        .withIoStats({.readBytes = before.readBytes + read, .writeBytes = before.writeBytes + written}).create();
    const auto args = parseCommand({"show", "--pid", std::to_string(workerPid), "--perf", "20"});
    ASSERT_TRUE(args.has_value());
    // The process record takes the first read.
    const auto dir = mockRootPath / std::to_string(workerPid);
    const auto io = serveFirstReads(dir / "io", before.toString(), 2);
    const auto stat = serveFirstReads(dir / "stat", MockProc::ProcStatData{.pid = workerPid, .comm = "worker"}.toString(), 2);
    const auto start = std::chrono::steady_clock::now();
    const auto output = commandOutput(mockRootPath, *args);
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    std::smatch match;
    ASSERT_TRUE(std::regex_search(output, match, std::regex(
        "\nPerformance \\(20 ms sample\\):\n  CPU:         ([0-9]+\\.[0-9])%\n"
        "  Read:        ([0-9]+) bytes/s\n  Write:       ([0-9]+) bytes/s\n$"))) << output;
    const auto ticksPerSecond = static_cast<double>(ProcessAnalyzer::getSystemClockTicksPerSecond().value());
    const double cpuSeconds = static_cast<double>(hoursOfTicks) / ticksPerSecond;
    EXPECT_GE(std::stod(match[1]), 99.9 * cpuSeconds / elapsed.count()) << output;
    EXPECT_LE(std::stod(match[1]), 100.1 * cpuSeconds * 1000 / args->perfDurationMs) << output;
    const auto expectRate = [&](unsigned long long rate, unsigned long long bytes) {
        EXPECT_GE(rate, static_cast<unsigned long long>(bytes / elapsed.count())) << output;
        EXPECT_LE(rate, 1000 * bytes / args->perfDurationMs) << output;
    };
    expectRate(std::stoull(match[2]), read);
    expectRate(std::stoull(match[3]), written);
}

TEST_F(UsageSamplingTest, TopRanksTheBusiestProcessFirst) {
    const auto first = MockProc::ProcStatData{.pid = workerPid, .comm = "busy"}.toString();
    const auto ticksPerSecond = ProcessAnalyzer::getSystemClockTicksPerSecond().value();
    constexpr unsigned long cpuSeconds = 10;
    const auto busyTicks = static_cast<unsigned long>(ticksPerSecond) * cpuSeconds;
    auto args = parseCommand({"top", "--count", "1"});
    ASSERT_TRUE(args);
    for (const auto& [withSystemStat, expected] : {
             std::pair{false, R"(=== Top processes by CPU \(500 ms sample\) ===\nPID         CPU%  NAME\n200 +([0-9]+\.[0-9])  busy\n)"},
             {true, R"(\[\{"pid": 200, "cpu_percent": ([0-9]+(?:\.[0-9]+)?), "name": "busy"\}\]\n)"},
         }) {
        if (withSystemStat) {
            mockProc->createFileAt("stat", "cpu 0 0 0 0\ncpu0 0 0 0 0\ncpu1 0 0 0 0\ncpu2 0 0 0 0\ncpu3 0 0 0 0\n");
        }
        mockProc->createStat(workerPid, {.pid = workerPid, .comm = "busy", .utime = busyTicks});
        const auto change = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", first);
        // The other one has the smaller PID and uses more than one CPU as well, but not enough to come first after a pause between the reads.
        mockProc->createStat(parentPid, {.pid = parentPid, .comm = "second", .utime = static_cast<unsigned long>(ticksPerSecond)});
        const auto secondChange = serveFirstReads(mockRootPath / std::to_string(parentPid) / "stat",
                                                  MockProc::ProcStatData{.pid = parentPid, .comm = "second"}.toString());
        const auto start = std::chrono::steady_clock::now();
        const auto output = commandOutput(mockRootPath, *args);
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        std::smatch match;
        ASSERT_TRUE(std::regex_match(output, match, std::regex(expected))) << output;
        const double percent = std::stod(match[1]);
        constexpr double rounding = 0.05; // The table shows one decimal.
        const double minPercent = 100 * cpuSeconds / elapsed.count();
        constexpr double maxPercent = 100 * cpuSeconds / 0.5;
        EXPECT_GE(percent, minPercent - rounding) << output;
        EXPECT_LE(percent, maxPercent + rounding) << output;
        args->outputFormat = "json";
    }
}

TEST_F(UsageSamplingTest, TopShowsFifteenEqualValuesInPidOrder) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr int processes = 40;
    for (int pid = 1; pid <= processes; ++pid) {
        mockProc->buildProcess(pid).withStatusField("VmRSS", "400 kB").withIoStats({}).create();
    }
    const std::vector expected{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    const std::regex row("\n([0-9]+) ");
    auto args = parseCommand({"top"});
    ASSERT_TRUE(args);
    for (const auto& [byMemory, byIo] : {std::pair{false, false}, {false, true}, {true, false}}) {
        args->topByMem = byMemory;
        args->topByIo = byIo;
        const auto start = std::chrono::steady_clock::now();
        const auto output = commandOutput(mockRootPath, *args);
        const auto sampled = std::chrono::steady_clock::now() - start;
        EXPECT_GE(sampled, std::chrono::milliseconds(byMemory ? 0 : 500));
        std::vector<int> pids;
        for (std::sregex_iterator match(output.begin(), output.end(), row), end; match != end; ++match) {
            pids.push_back(std::stoi((*match)[1]));
        }
        EXPECT_EQ(pids, expected) << output;
    }
}

TEST_F(CliCommandsTest, TopByIoShowsCpuOfBusyChild) {
    auto parsed = parseCommand({"top", "--io", "--sample", "500", "-o", "ndjson"});
    ASSERT_TRUE(parsed);
    const auto parent = ::getpid();
    const auto child = ::fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
        while (::getppid() == parent) {}
        ::_exit(0);
    }
    parsed->pid = child;
    parsed->filtered = true;
    const std::regex cpu(R"("write_bytes_per_sec": (?:\d+|null), "cpu_percent": ([0-9.]+), )");
    bool busy = false;
    // A busy host can leave the child without a full tick in one sample.
    for (int attempt = 0; attempt < 3 && !busy; ++attempt) {
        const auto output = commandOutput("/proc", *parsed);
        std::smatch match;
        if (!std::regex_search(output, match, cpu)) {
            ADD_FAILURE() << output;
            break;
        }
        const double share = std::stod(match[1]);
        busy = share > 0 && share <= 110; // One thread, allowing for tick rounding.
    }
    EXPECT_EQ(::kill(child, SIGKILL), 0);
    EXPECT_EQ(::waitpid(child, nullptr, 0), child);
    EXPECT_TRUE(busy);
}

TEST_F(UsageSamplingTest, TopByIoAddsReadsAndWrites) {
    constexpr unsigned long long unit = 1'000'000'000'000'000; // more digits than a column has
    constexpr int bothPid = 300;
    const auto zero = MockProc::ProcIoStats{}.toString();
    const auto ticks = static_cast<unsigned long>(ProcessAnalyzer::getSystemClockTicksPerSecond().value());
    for (const bool json : {false, true}) {
        SCOPED_TRACE(json ? "json" : "table");
        mockProc->buildProcess(parentPid).withName("reader").withIoStats({.readBytes = 4 * unit}).create();
        mockProc->buildProcess(workerPid).withName("writer").withIoStats({.writeBytes = 4 * unit}).create();
        mockProc->buildProcess(bothPid).withName("both").withIoStats({.readBytes = 3 * unit, .writeBytes = 3 * unit}).create();
        const auto args = json ? parseCommand({"top", "--io", "--output", "json"})
                               : parseCommand({"top", "--io"});
        ASSERT_TRUE(args);
        std::vector<std::jthread> firstReads;
        // Only a CPU sample spanning the first I/O read sees this second of CPU time.
        firstReads.push_back(serveFirstReads(mockRootPath / std::to_string(parentPid) / "io", zero, 1, [&] {
            mockProc->createStat(parentPid, {.pid = parentPid, .comm = "reader", .utime = ticks});
        }));
        for (const int pid : {workerPid, bothPid}) {
            firstReads.push_back(serveFirstReads(mockRootPath / std::to_string(pid) / "io", zero));
        }
        const auto start = std::chrono::steady_clock::now();
        const auto output = commandOutput(mockRootPath, *args);
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
        const auto expectRate = [&](unsigned long long rate, unsigned long long bytes) {
            EXPECT_GE(rate, static_cast<unsigned long long>(bytes / elapsed.count())) << output;
            EXPECT_LE(rate, 2 * bytes) << output; // At least 500 ms between reads.
        };

        // Each process has its own time between two reads, so the printed rates decide which order is right.
        const std::regex row(json
            ? R"("read_bytes_per_sec": (\d+), "write_bytes_per_sec": (\d+), "cpu_percent": ([0-9.]+), "name": "([a-z]+))"
            : R"(\n\d+ +(\d+) +(\d+) +(\d+\.\d) +([a-z]+))");
        std::vector<unsigned long long> sums;
        for (std::sregex_iterator match(output.begin(), output.end(), row), end; match != end; ++match) {
            const auto read = std::stoull((*match)[1]);
            const auto written = std::stoull((*match)[2]);
            const auto percent = std::stod((*match)[3]);
            const auto name = (*match)[4].str();
            const auto bytes = name == "both" ? 3 * unit : 4 * unit;
            expectRate(read, name == "writer" ? 0 : bytes);
            expectRate(written, name == "reader" ? 0 : bytes);
            if (name == "reader") {
                EXPECT_GE(percent, (100.0 / elapsed.count()) - 0.05) << output;
                EXPECT_LE(percent, 200.05) << output;
            } else {
                EXPECT_EQ(percent, 0.0) << output;
            }
            sums.push_back(read + written);
        }
        EXPECT_EQ(sums.size(), 3U) << output;
        EXPECT_TRUE(std::ranges::is_sorted(sums, std::greater{})) << output;
    }
}

TEST_F(UsageSamplingTest, TopColumnsShowTheOwnerAndEscapeArgumentsInEveryRanking) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    const std::string tail(60, 'x');
    mockProc->buildProcess(workerPid).withName("python3").withIoStats({})
        .withStatusField("Uid", "1000 1 1 1")
        .withCmdline({"python3", "a\nb\x1b", tail}).create();
    const std::regex owner(R"(\n200 +[0-9. ]+  alice\b)");
    auto user = parseCommand({"top", "--columns", "user"});
    ASSERT_TRUE(user);
    auto args = parseCommand({"top", "--columns", "user,cmdline"});
    ASSERT_TRUE(args);
    for (const auto& [mem, io] : {std::pair{false, false}, {false, true}, {true, false}}) {
        user->topByMem = mem;
        user->topByIo = io;
        const auto ownerOnly = commandOutput(mockRootPath, *user);
        EXPECT_TRUE(std::regex_search(ownerOnly, owner)) << ownerOnly;

        args->topByMem = mem;
        args->topByIo = io;
        args->noTruncateCmdline = false;
        const auto text = commandOutput(mockRootPath, *args);
        EXPECT_TRUE(text.contains(mem ? "RSS (KB)" : io ? "Write B/s    CPU%" : "CPU%")) << text;
        EXPECT_TRUE(text.contains("USER") && text.contains("CMDLINE")) << text;
        EXPECT_FALSE(text.contains("NAME")) << text;
        EXPECT_TRUE(std::regex_search(text, owner)) << text;
        EXPECT_TRUE(text.contains("python3 a\\nb\\x1b ")) << text;
        EXPECT_EQ(std::ranges::count(text, '\n'), 3);
        EXPECT_TRUE(text.ends_with("~\n")) << text;
        std::istringstream lines(text);
        for (std::string line; std::getline(lines, line);) {
            EXPECT_LE(line.size(), 80U) << line;
            if (io && line.starts_with("200 ")) { EXPECT_EQ(line.size(), 80U) << line; }
        }

        args->noTruncateCmdline = true;
        const auto full = commandOutput(mockRootPath, *args);
        EXPECT_TRUE(full.contains("python3 a\\nb\\x1b " + tail)) << full;
        EXPECT_FALSE(full.ends_with("~\n")) << full;
    }
}

TEST_F(UsageSamplingTest, TopColumnsKeepRankingKeysOnceAndOnlyExposeArgumentsOnRequest) {
    const std::string tail(60, 'x');
    mockProc->buildProcess(workerPid).withName("python3").withStatusField("VmRSS", "300 kB")
        .withCmdline({"python3", "--password=demo\n\x1b" + tail}).create();
    const auto plain = parseCommand({"top", "--mem", "-o", "json"});
    ASSERT_TRUE(plain);
    EXPECT_EQ(commandOutput(mockRootPath, *plain),
              "[{\"pid\": 200, \"rss_kb\": 300, \"name\": \"python3\"}]\n");
    auto args = parseCommand({"top", "--mem", "--columns=pid,rss,uid,user,cmdline", "-o", "json"});
    ASSERT_TRUE(args);
    EXPECT_EQ(commandOutput(mockRootPath, *args),
              "[{\"pid\": 200, \"rss_kb\": 300, \"uid\": null, \"user\": null, "
              "\"cmdline\": \"python3 --password=demo\\n\\u001b" + tail + "\"}]\n");
    args->topByMem = false;
    args->topByIo = true;
    mockProc->createCmdline(workerPid, {});
    EXPECT_EQ(commandOutput(mockRootPath, *args),
              "[{\"pid\": 200, \"read_bytes_per_sec\": null, \"write_bytes_per_sec\": null, "
              "\"cpu_percent\": 0, \"rss_kb\": 300, \"uid\": null, \"user\": null, \"cmdline\": \"\"}]\n");

    const auto onlyPid = parseCommand({"top", "--mem", "--columns", "pid", "-o", "json"});
    ASSERT_TRUE(onlyPid);
    EXPECT_EQ(commandOutput(mockRootPath, *onlyPid), "[{\"pid\": 200, \"rss_kb\": 300}]\n");

    constexpr unsigned long bootTime = 1700000000;
    mockProc->createSystemStat(MockProc::SystemStatData{.btime = bootTime});
    const auto timed = parseCommand({"top", "--mem", "--columns", "start-time,elapsed-time"});
    ASSERT_TRUE(timed);
    const auto timedTable = commandOutput(mockRootPath, *timed);
    EXPECT_TRUE(timedTable.contains("START-TIME (UTC)") && timedTable.contains("2023-11-14 22:13:20")) << timedTable;
    auto timedJson = *timed;
    timedJson.outputFormat = "json";
    const auto checkTimes = [&] {
        const auto jsonOut = commandOutput(mockRootPath, timedJson);
        EXPECT_TRUE(jsonOut.contains("\"start_time\": \"2023-11-14T22:13:20Z\"")) << jsonOut;
        EXPECT_TRUE(std::regex_search(jsonOut, std::regex(R"("elapsed_time_seconds": [0-9]+)"))) << jsonOut;
    };
    checkTimes();
    mockProc->buildProcess(parentPid).withIoStats({}).create();
    timedJson.topByMem = false;
    timedJson.pid = parentPid;
    timedJson.filtered = true;
    checkTimes();
    timedJson.topByIo = true;
    checkTimes();
}

TEST_F(UsageSamplingTest, TopReadsDetailsOnlyForDisplayedRows) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    constexpr int limit = 5;
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    for (int pid = 1; pid <= limit + 1; ++pid) {
        mockProc->buildProcess(pid).withName("worker").withIoStats({}).create();
    }
    const auto shownDir = mockRootPath / "1";
    const auto hiddenDir = mockRootPath / std::to_string(limit + 1);
    const int rootWatch = ::inotify_add_watch(events.get(), mockRootPath.c_str(), IN_OPEN | IN_CLOSE_NOWRITE);
    ASSERT_GE(rootWatch, 0);
    const int systemWatch = ::inotify_add_watch(events.get(), (mockRootPath / "stat").c_str(), IN_OPEN | IN_CLOSE_NOWRITE);
    ASSERT_GE(systemWatch, 0);
    const int statWatch = ::inotify_add_watch(events.get(), (hiddenDir / "stat").c_str(), IN_OPEN | IN_CLOSE_NOWRITE);
    ASSERT_GE(statWatch, 0);
    std::vector<int> hiddenDetailWatches;
    std::vector<int> shownDetailWatches;
    for (const auto* details : {"status", "io", "cmdline"}) {
        const int hiddenWd = ::inotify_add_watch(events.get(), (hiddenDir / details).c_str(), IN_OPEN);
        ASSERT_GE(hiddenWd, 0);
        hiddenDetailWatches.push_back(hiddenWd);
        const int shownWd = ::inotify_add_watch(events.get(), (shownDir / details).c_str(), IN_OPEN);
        ASSERT_GE(shownWd, 0);
        shownDetailWatches.push_back(shownWd);
    }
    ParsedArguments args;
    args.command = "top";
    args.topCount = limit;
    const auto checkReads = [&] {
        for (int attempt = 1;; ++attempt) {
            const auto output = commandOutput(mockRootPath, args);
            EXPECT_EQ(std::ranges::count(output, '\n'), limit + 2);
            const bool details = std::ranges::contains(args.selectedColumns, "cmdline");
            EXPECT_EQ(output.contains("CMDLINE"), details);
            EXPECT_EQ(output.contains("START-TICKS"), std::ranges::contains(args.selectedColumns, "start-ticks"));
            int rootOpens = 0;
            int systemStatOpens = 0;
            int statOpens = 0;
            int hiddenDetailOpens = 0;
            int shownDetailOpens = 0;
            std::array<char, 4096> buffer{};
            while (true) {
                const auto size = ::read(events.get(), buffer.data(), buffer.size());
                if (size < 0 && errno == EAGAIN) break;
                ASSERT_GT(size, 0);
                for (std::size_t offset = 0; std::cmp_less(offset, size);) {
                    inotify_event event{};
                    std::memcpy(&event, buffer.data() + offset, sizeof(event));
                    offset += sizeof(event) + event.len;
                    // The root watch also reports opens of its children by name.
                    if (event.len != 0 || (event.mask & IN_OPEN) == 0U) continue;
                    if (event.wd == rootWatch) ++rootOpens;
                    else if (event.wd == systemWatch) ++systemStatOpens;
                    else if (event.wd == statWatch) ++statOpens;
                    else if (std::ranges::contains(hiddenDetailWatches, event.wd)) ++hiddenDetailOpens;
                    else if (std::ranges::contains(shownDetailWatches, event.wd)) ++shownDetailOpens;
                }
            }
            // A program that searches the temporary folder opens this one as well.
            if (rootOpens > 1 && attempt < 5) continue;
            EXPECT_EQ(rootOpens, 1);
            EXPECT_EQ(systemStatOpens, details ? 1 : 0);
            EXPECT_EQ(statOpens, args.name ? 3 : 2);
            const int ioReads = args.topByIo ? 2 : 0;
            const int filterReads = args.name ? 3 : 0; // status, io and cmdline
            EXPECT_EQ(hiddenDetailOpens, ioReads + filterReads);
            EXPECT_EQ(shownDetailOpens > ioReads + filterReads, details);
            return;
        }
    };

    checkReads();
    args.selectedColumns = {"name", "start-ticks"};
    checkReads();
    args.selectedColumns = {"user", "cmdline"};
    checkReads();
    args.topByIo = true;
    checkReads();
    args.name = "worker";
    args.filtered = true;
    checkReads();
    args.topByIo = false;
    checkReads();
}

TEST_F(CliCommandsTest, TopRanksTwoChildrenTogether) {
    const ChildProcess first;
    const ChildProcess second;
    const auto pids = std::format("{},{},{}", second.pid(), first.pid(), second.pid());
    const auto parsed = parseCommand({"top", "--pid", pids, "--sample", "1", "--columns", "pid", "-o", "json"});
    ASSERT_TRUE(parsed);
    const auto output = commandOutput("/proc", *parsed);
    EXPECT_EQ(std::ranges::count(output, '['), 1) << output;
    EXPECT_EQ(std::ranges::count(output, '{'), 2) << output;
    for (const auto pid : {first.pid(), second.pid()}) {
        EXPECT_TRUE(output.contains(std::format(R"("pid": {}, "cpu_percent": )", pid))) << output;
    }
}

TEST_F(CliCommandsTest, TopSkipsNonLeaderThreadId) {
    ProcessAnalyzer live("/proc");
    const std::jthread worker([&] {
        args.command = "top";
        args.pid = currentThreadId();
        args.filtered = true;
        args.outputFormat = "json";
        for (const bool byIo : {false, true}) {
            args.topByIo = byIo;
            out.str("");
            EXPECT_EQ(runCommand(args, live), ExitStatus::noMatch);
            EXPECT_EQ(out.str(), "[]\n");
        }
    });
}

TEST_F(UsageSamplingTest, TopUsesTheTimeOfEachRow) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    for (int pid : {parentPid, workerPid}) mockProc->buildProcess(pid).create();
    const auto args = parseCommand({"top", "--columns", "elapsed-time", "-o", "json"});
    ASSERT_TRUE(args);

    // Both processes started together. Hold the first record until the clock has advanced.
    const auto delay = serveFirstReads(mockRootPath / std::to_string(parentPid) / "status", "", 1, [] {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    });
    const auto now = [] { return std::chrono::system_clock::to_time_t(std::chrono::system_clock::now()); };
    const auto before = now();
    const auto output = commandOutput(mockRootPath, *args);
    const auto after = now();
    std::smatch times;
    ASSERT_TRUE(std::regex_search(output, times, std::regex(
        R"("elapsed_time_seconds": (\d+).*"elapsed_time_seconds": (\d+))"))) << output;
    EXPECT_GT(std::stoll(times[2]), std::stoll(times[1]));
    // The machine of the test started at the epoch.
    EXPECT_GE(std::stoll(times[1]), before);
    EXPECT_LE(std::stoll(times[2]), after);
}

TEST_F(UsageSamplingTest, TopByMemoryStreamsOneReportAndRejectsAnIncompleteFrame) {
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(memory_sanitizer) || __has_feature(undefined_behavior_sanitizer)
    GTEST_SKIP() << "Sanitizers need more address space";
#endif
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    constexpr int processes = 40;
    constexpr std::size_t length = 128UZ * 1024;
    mockProc->createFileAt("cmdline", std::string(length, 'x'));
    for (int pid = 1; pid <= processes; ++pid) {
        mockProc->createStat(pid, {.pid = pid, .comm = "worker"});
        mockProc->createSymlinkAt(std::to_string(pid) + "/cmdline", "../cmdline");
    }
    ProcessAnalyzer analyzer(mockRootPath);
    auto args = parseCommand({"top", "--mem", "--count", std::to_string(processes), "--columns", "cmdline",
                              "--no-truncate-cmdline"});
    ASSERT_TRUE(args);

    // Allow room for the command lines and a row at a time.
    rlim_t pages = 0;
    ASSERT_TRUE(std::ifstream("/proc/self/statm") >> pages);
    constexpr auto allowance = 2UZ * processes * length;
    const auto limit = (pages * ::sysconf(_SC_PAGESIZE)) + allowance;
    const rlimit memory{.rlim_cur = limit, .rlim_max = limit};
    const auto check = [&] {
        ASSERT_EQ(::setrlimit(RLIMIT_AS, &memory), 0);
        std::ofstream table(mockRootPath / "table");
        const ScopedCoutBuf redirect(table.rdbuf());
        EXPECT_EQ(runCommand(*args, analyzer), ExitStatus::ok);
        EXPECT_GT(table.tellp(), static_cast<std::streamoff>(processes * length));

        table.close(); // Stop the watch if it tries to print a partial frame.
        args->watchIntervalSeconds = 0;
        EXPECT_THROW(runCommand(*args, analyzer), std::bad_alloc);
    };
    EXPECT_EXIT({
        check();
        mockProc.reset();
        exitWithAssertions();
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(UsageSamplingTest, TopReportsDescriptorExhaustionWhenReadingNames) {
#if __has_feature(address_sanitizer)
    GTEST_SKIP() << "The address sanitizer needs descriptors of its own";
#endif
    mockProc->createSystemStat(MockProc::SystemStatData{});
    const MockProc::ProcStatData stat{.pid = workerPid, .comm = "worker"};
    mockProc->createStat(workerPid, stat);
    ProcessAnalyzer analyzer(mockRootPath);
    const auto args = parseCommand({"top", "--output", "json"});
    ASSERT_TRUE(args);
    EXPECT_EXIT({
        // The second sample already has its descriptor. The name lookup needs the next one.
        const auto samples = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", stat.toString(), 2, [] {
            const rlimit none{};
            if (::setrlimit(RLIMIT_NOFILE, &none) != 0) ::_exit(2);
        });
        std::ostringstream out;
        const ScopedCoutBuf redirect(out.rdbuf());
        const int result = runCommand(*args, analyzer);
        ::_exit(out.view().empty() ? result : 2);
    }, testing::ExitedWithCode(ExitStatus::error), std::format("Error sampling process CPU usage: {}", std::strerror(EMFILE)));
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
    args.topCount = 1;
    args.name = "worker";
    args.filtered = true;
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
                         "\"cpu_percent\": 0, \"name\": \"other worker\"}]\n");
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
    args.filtered = true;
    for (const bool byIo : {false, true}) {
        SCOPED_TRACE(byIo ? "I/O" : "CPU");
        args.topByIo = byIo;
        mockProc->createStat(workerPid, stat);
        // Only the filter and the first sample see the shell before it calls exec.
        const auto shell = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", original, 2);
        std::ostringstream out;
        const ScopedCoutBuf redirect(out.rdbuf());
        EXPECT_EQ(runCommand(args, analyzer), 0);
        EXPECT_EQ(out.str(), byIo ? "=== Top filtered processes by disk I/O (500 ms sample) ===\n"
                                    "PID           Read B/s     Write B/s    CPU%  NAME\n"
                                    "200                N/A           N/A     0.0  python3\n"
                                  : "=== Top filtered processes by CPU (500 ms sample) ===\n"
                                    "PID         CPU%  NAME\n"
                                    "200          0.0  python3\n");
    }
}

TEST_F(UsageSamplingTest, TopDropsPidReusedAfterTheSample) {
    mockProc->createSystemStat(MockProc::SystemStatData{});
    mockProc->buildProcess(parentPid).withName("idle").create();
    MockProc::ProcStatData stat{.pid = workerPid, .comm = "worker", .starttime = 1};
    const auto original = stat.toString();
    ++stat.starttime;
    mockProc->createStat(workerPid, stat);
    const auto args = parseCommand({"top", "--output", "json"});
    ASSERT_TRUE(args.has_value());
    // Both samples see the original process, the search for its name finds the new one.
    const auto samples = serveFirstReads(mockRootPath / std::to_string(workerPid) / "stat", original, 2);
    EXPECT_EQ(commandOutput(mockRootPath, *args), "[{\"pid\": 100, \"cpu_percent\": 0, \"name\": \"idle\"}]\n");
}

TEST_F(CliCommandsTest, SystemJson) {
    mockProc.createFileAt("loadavg", "0.25 0.5 1.5 1/2 200\n");
    args.command = "system";
    args.outputFormat = "json";

    EXPECT_EQ(runCommand(args, analyzer), 0);

    EXPECT_TRUE(std::regex_match(out.str(), std::regex(
        R"(\{\n  "report_time": "\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ",\n)"
        R"(  "load_average": \{"one": 0\.25, "five": 0\.5, "fifteen": 1\.5\}\n\}\n)"))) << out.str();
    EXPECT_NE(err.str().find("Error reading memory:"), std::string::npos);
}

TEST_F(CliCommandsTest, ReportTimeIsTakenBeforeReading) {
    using namespace std::chrono;
    const auto now = [] { return floor<seconds>(system_clock::now()); };
    args.outputFormat = "json";
    mockProc.createFileAt("loadavg", "");
    const auto parentStat = MockProc::ProcStatData{.pid = parentPid, .comm = "parent"}.toString();
    // The first file that each report reads below a process, and what the delayed read gives.
    for (const auto& [report, file, text] : std::to_array<std::array<std::string, 3>>({
             {"system", "loadavg", "0.25 0.5 1.5 1/2 200\n"}, {"summary", "100/status", ""}, {"top --mem", "100/status", ""},
             {"top", "100/stat", ""}, {"summary --subtree", "100/stat", parentStat},
         })) {
        SCOPED_TRACE(report);
        args.command = report.substr(0, report.find(' '));
        args.topByMem = report == "top --mem";
        if (report == "summary --subtree") args.subtreePid = parentPid;
        if (args.command == "top") args.outputFormat = "ndjson";
        out.str("");
        sys_seconds reading;
        // Hold the read open until a timestamp taken at the end would differ.
        auto delay = serveFirstReads(analyzer.getProcPath() / file, text, 1, [&] {
            reading = now();
            std::this_thread::sleep_until(reading + seconds(1));
        });
        const auto before = now();
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::ok);
        delay.join();
        const auto output = out.str();
        std::smatch match;
        ASSERT_TRUE(std::regex_search(output, match, std::regex(R"re("report_time": "([^"]+)")re"))) << output;
        EXPECT_GE(match[1].str(), std::format("{:%FT%TZ}", before));
        EXPECT_LE(match[1].str(), std::format("{:%FT%TZ}", reading));
    }
}

#ifndef SYS_clone3
#define SYS_clone3 SYS_clone // An older C library knows and uses only clone().
#endif

using SystemWithoutThreadsTest = CliCommandsTest;

TEST_F(SystemWithoutThreadsTest, PrintsReport) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed";
    populateSystemTree();
    args.command = "system";
    // A thread limit answers with EAGAIN, a container whose filter does not know clone3() with EPERM.
    for (const auto& [error, json] : {std::pair{EAGAIN, false}, {EPERM, false}, {EPERM, true}}) {
        const auto section = json ? "\"system_activity_rates\"" : "=== System Activity Rates (200 ms sample) ===";
        SCOPED_TRACE(std::strerror(error));
        EXPECT_EXIT({
            if (!refuseSystemCalls({SYS_clone3, SYS_clone}, error)) ::_exit(2);
            constexpr std::chrono::milliseconds sample{400};
            if (json) {
                args.outputFormat = "json";
                args.sampleDurationMs = sample.count();
            }
            err.str(""); // GoogleTest warns here when a thread of an earlier test is still ending.
            const auto start = std::chrono::steady_clock::now();
            const int status = runCommand(args, analyzer);
            // Without threads all five measurements wait in turn.
            if (json && std::chrono::steady_clock::now() - start < 5 * sample) ::_exit(3);
            ::_exit(status == 0 && out.str().contains(section) && err.str().empty() ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
    }
}

TEST_F(CliCommandsTest, SampleSetsTheWaitAndHeadings) {
    populateSystemTree();
    mockProc.createIo(parentPid, {});
    mockProc.createIo(workerPid, {});
    constexpr std::chrono::milliseconds sample{750};
    args.sampleDurationMs = sample.count();
    const auto check = [&](std::initializer_list<std::string_view> headings) {
        out.str("");
        const auto start = std::chrono::steady_clock::now();
        expectSuccess();
        EXPECT_GE(std::chrono::steady_clock::now() - start, sample);
        for (const auto heading : headings) {
            EXPECT_TRUE(out.view().contains(std::format("=== {} ({} ms sample) ===", heading, sample.count()))) << out.str();
        }
    };
    args.command = "system";
    check({"CPU Usage", "Network Interface Rates", "Disk I/O Rates", "System Activity Rates"});
    args.command = "top";
    check({"Top processes by CPU"});
    args.topByIo = true;
    args.pid = workerPid; // The sample of a single process takes another path.
    args.filtered = true;
    check({"Top filtered processes by disk I/O"});
}

TEST_F(CliCommandsTest, SystemSamplesOverlap) {
    populateSystemTree();
    args.command = "system";
    const auto overlap = [&](std::chrono::milliseconds sampleTime) {
        const auto start = std::chrono::steady_clock::now();
        expectSuccess();
        const auto elapsed = std::chrono::steady_clock::now() - start;
        EXPECT_GE(elapsed, sampleTime);
        return elapsed < sampleTime + std::chrono::milliseconds(180);
    };
    // A busy machine gets more than one try.
    constexpr std::chrono::milliseconds usual(200);
    EXPECT_TRUE(overlap(usual) || overlap(usual) || overlap(usual));
    constexpr std::chrono::milliseconds brief(20);
    args.sampleDurationMs = brief.count();
    EXPECT_TRUE(overlap(brief) || overlap(brief) || overlap(brief));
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
    EXPECT_EQ(runCommand(args, emptyAnalyzer), ExitStatus::error);
    EXPECT_TRUE(out.str().empty());
    EXPECT_NE(err.str().find("Error reading memory: "), std::string::npos);
    EXPECT_NE(err.str().find("Error reading load average: "), std::string::npos);

    for (const auto* format : {"json", "ndjson"}) {
        out.str("");
        err.str("");
        args.outputFormat = format;
        EXPECT_EQ(runCommand(args, emptyAnalyzer), ExitStatus::error);
        EXPECT_TRUE(out.str().empty());
        EXPECT_NE(err.str().find("Error reading memory: "), std::string::npos);
        EXPECT_NE(err.str().find("Error reading load average: "), std::string::npos);
    }
}

TEST_F(CliCommandsTest, SecondReportKeepsTheNumberFormat) {
    populateSystemTree();
    args.command = "system";

    expectSuccess();
    const std::string firstReport = out.str();
    EXPECT_NE(firstReport.find("17.42\n"), std::string::npos) << firstReport;
    EXPECT_NE(firstReport.find("0.04\n"), std::string::npos) << firstReport;

    out.str("");
    out.clear();
    err.str("");
    err.clear();

    expectSuccess();
    EXPECT_EQ(out.str(), firstReport);
}

class WatchFrameTest : public CliCommandsTest {
    utils::ScopedFd terminal{::posix_openpt(O_RDWR | O_NOCTTY)};

    void SetUp() override {
        CliCommandsTest::SetUp();
        if (terminal.get() < 0) GTEST_SKIP() << "No pseudoterminal is available";
        args.watchIntervalSeconds = 0;
    }

protected:
    class ScopedStderrFd {
    public:
        explicit ScopedStderrFd(int targetFd) : saved(::dup(STDERR_FILENO)) {
            EXPECT_GE(saved.get(), 0);
            EXPECT_EQ(::dup2(targetFd, STDERR_FILENO), STDERR_FILENO);
        }
        ~ScopedStderrFd() {
            if (saved.get() >= 0) {
                EXPECT_EQ(::dup2(saved.get(), STDERR_FILENO), STDERR_FILENO);
            }
        }
        ScopedStderrFd(const ScopedStderrFd&) = delete;
        ScopedStderrFd& operator=(const ScopedStderrFd&) = delete;
        ScopedStderrFd(ScopedStderrFd&&) = delete;
        ScopedStderrFd& operator=(ScopedStderrFd&&) = delete;

    private:
        utils::ScopedFd saved;
    };

    [[nodiscard]] int terminalFd() const { return terminal.get(); }

    void setWindow(unsigned short rows, unsigned short cols) {
        const winsize size{.ws_row = rows, .ws_col = cols, .ws_xpixel = 0, .ws_ypixel = 0};
        ASSERT_EQ(::ioctl(terminal.get(), TIOCSWINSZ, &size), 0);
    }

    static std::vector<MockProc::NetDevStats> makeInterfaces(std::size_t count) {
        std::vector<MockProc::NetDevStats> interfaces;
        interfaces.reserve(count);
        for (std::size_t i = 0; i < count; ++i) {
            interfaces.push_back({.interface = std::format("eth{}", i)});
        }
        return interfaces;
    }

    // Gives stdout back before the assertions, so that the terminal does not swallow their messages.
    int runOnTerminal(ProcessAnalyzer& target) {
        const StdoutFdCapture captureFd;
        EXPECT_EQ(::dup2(terminal.get(), STDOUT_FILENO), STDOUT_FILENO);
        return runCommand(args, target);
    }

    int runOnTerminal() { return runOnTerminal(analyzer); }

    int runInFile() {
        const StdoutFdCapture captureFd;
        return runCommand(args, analyzer);
    }
};

TEST_F(UsageSamplingTest, NdjsonWatchStopsWhenThePipeCloses) {
    mockProc->createFileAt("mounts", "");
    mockProc->buildProcess(parentPid).withName("parent").withStatusField("VmRSS", "120 kB").create();
    ProcessAnalyzer analyzer(mockRootPath);
    for (const auto* command : {"top", "system"}) {
        SCOPED_TRACE(command);
        auto args = parseCommand({command, "--watch", "1", "-o", "ndjson"});
        ASSERT_TRUE(args);
        args->topByMem = args->command == "top";
        std::array<int, 2> pipe{};
        ASSERT_EQ(::pipe(pipe.data()), 0);
        utils::ScopedFd reader(pipe[0]);
        utils::ScopedFd writer(pipe[1]);
        std::cout.flush();
        const auto child = ::fork();
        ASSERT_GE(child, 0);
        if (child == 0) {
            reader.close();
            if (::dup2(writer.get(), STDOUT_FILENO) < 0) ::_exit(2);
            writer.close();
            std::ostringstream errors;
            std::cerr.rdbuf(errors.rdbuf());
            ::_exit(runCommand(*args, analyzer));
        }
        writer.close();
        std::string reports;
        int lines = 0;
        char ch = 0;
        while (lines < 2 && ::read(reader.get(), &ch, 1) == 1) {
            reports += ch;
            if (ch == '\n') ++lines;
        }
        reader.close();
        int status = 0;
        ASSERT_EQ(::waitpid(child, &status, 0), child);
        EXPECT_TRUE((WIFSIGNALED(status) && WTERMSIG(status) == SIGPIPE) ||
                    (WIFEXITED(status) && WEXITSTATUS(status) == ExitStatus::error));
        const std::string row = args->topByMem ? R"("pid": 100, "rss_kb": 120, "name": "parent")"
                                               : R"("disk_usage": \[\])";
        const std::regex pair(R"((\{"report_time": "\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", )" + row + R"(\}\n){2})");
        EXPECT_TRUE(std::regex_match(reports, pair)) << reports;
    }
}

TEST_F(CliCommandsTest, EmptyNdjsonRankingNoticesAClosedPipe) {
    class Frames : public std::stringbuf {
    public:
        int flushes = 0;
        int sync() override { return ++flushes < 2 ? 0 : -1; }
    } frames;
    args.command = "top";
    args.topByMem = true;
    args.name = "absent";
    args.outputFormat = "ndjson";
    args.watchIntervalSeconds = 0;
    std::array<int, 2> pipe{};
    ASSERT_EQ(::pipe(pipe.data()), 0);
    const utils::ScopedFd writer(pipe[1]);
    ASSERT_EQ(::close(pipe[0]), 0);
    int status = 0;
    {
        const StdoutFdCapture captureFd;
        ASSERT_EQ(::dup2(writer.get(), STDOUT_FILENO), STDOUT_FILENO);
        const ScopedCoutBuf redirect(&frames);
        status = runCommand(args, analyzer);
    }
    EXPECT_EQ(status, ExitStatus::error);
    EXPECT_LT(frames.flushes, 2);
    EXPECT_EQ(frames.str(), "");
    EXPECT_TRUE(err.str().contains(std::generic_category().message(EPIPE))) << err.str();
}

TEST_F(WatchFrameTest, NdjsonFlushesWholeReportsOnATerminal) {
    class Frames : public std::stringbuf {
    public:
        std::string first;
        int flushes = 0;
        int sync() override {
            if (++flushes == 2) return -1;
            first = str();
            str("");
            using namespace std::chrono;
            if (!first.empty()) std::this_thread::sleep_until(floor<seconds>(system_clock::now()) + seconds(1));
            return 0;
        }
    };
    setWindow(2, 8);
    args.outputFormat = "ndjson";
    mockProc.createFileAt("mounts", "");
    args.topCount = 1;
    for (const auto& [command, byIo, noMatch] : {
             std::tuple{"top", true, false}, {"system", false, false}, {"top", false, true}, {"summary", false, true},
         }) {
        SCOPED_TRACE(command);
        args.command = command;
        args.topByIo = byIo;
        // For summary the failing flush is the last one requested.
        args.iterations = args.command == "summary" ? std::optional{2} : std::nullopt;
        if (noMatch) args.name = "sixteen-letters!";
        args.filtered = noMatch;
        err.str("");
        Frames frames;
        const ScopedCoutBuf redirect(&frames);
        auto* savedTie = std::cerr.tie(nullptr); // Count only the flush at the end of a report.
        const int result = runOnTerminal();
        std::cerr.tie(savedTie);
        EXPECT_EQ(result, ExitStatus::error);
        EXPECT_EQ(frames.flushes, 2);
        if (byIo || noMatch) {
            EXPECT_TRUE(err.str().starts_with("Note: ")) << err.str();
            EXPECT_EQ(std::ranges::count(err.str(), '\n'), 2) << err.str(); // One note and the write error.
        }
        if (noMatch && args.command == "top") {
            EXPECT_EQ(frames.first, "");
            EXPECT_EQ(frames.str(), "");
            continue;
        }
        std::string fields = R"("disk_usage": \[\])";
        if (byIo) {
            fields = R"("pid": 100, "read_bytes_per_sec": null, "write_bytes_per_sec": null, "cpu_percent": 0, "name": "parent")";
        } else if (args.command == "summary") {
            fields = R"("process_count": 0, "by_state": \{\}, "zombie_count": 0, )"
                     R"("total_threads": 0, "total_rss_kb": 0, "total_vm_kb": 0)";
        }
        const std::regex row(std::string(R"re(\{"report_time": "(\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ)", )re")
                             + fields + R"(\}\n)");
        const std::string second = frames.str();
        std::smatch firstTime;
        std::smatch secondTime;
        ASSERT_TRUE(std::regex_match(frames.first, firstTime, row)) << frames.first;
        ASSERT_TRUE(std::regex_match(second, secondTime, row)) << second;
        EXPECT_LT(firstTime[1].str(), secondTime[1].str());
    }
}

TEST_F(WatchFrameTest, SamplesBeforeClearingTheTerminal) {
    // An early clear would take the sampled entry away from the sample still to come.
    class FrameBuffer : public StopOnSecondMarkerBuf {
    public:
        explicit FrameBuffer(fs::path path) : StopOnSecondMarkerBuf("\n"), entry(std::move(path)) {}

        ~FrameBuffer() override {
            if (!moved.empty()) {
                std::error_code ec;
                fs::rename(moved, entry, ec);
            }
        }

        FrameBuffer(const FrameBuffer&) = delete;
        FrameBuffer& operator=(const FrameBuffer&) = delete;
        FrameBuffer(FrameBuffer&&) = delete;
        FrameBuffer& operator=(FrameBuffer&&) = delete;

        int_type overflow(int_type ch) override {
            if (str().empty()) {
                moved = entry;
                moved += ".moved";
                fs::rename(entry, moved);
            }
            return StopOnSecondMarkerBuf::overflow(ch);
        }

    private:
        fs::path entry;
        fs::path moved;
    };

    for (const auto* command : {"top", "system", "summary"}) {
        SCOPED_TRACE(command);
        populateSystemTree();
        args.command = command;
        err.str("");
        const fs::path sampled = args.command == "system" ? analyzer.getProcPath() / "stat" : analyzer.getProcPath();
        FrameBuffer buffer(sampled);
        const ScopedCoutBuf redirect(&buffer);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        EXPECT_TRUE(buffer.str().starts_with("\033[2J\033[H=== ")) << buffer.str();
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
    }
}

TEST_F(WatchFrameTest, ClearsTheTerminalBeforeEveryFrame) {
    for (const auto& [command, byMemory, start] : {
             std::tuple{"top", true, "=== Top processes by resident memory ===\n"},
             std::tuple{"summary", false, "=== Process Summary ===\n"},
         }) {
        SCOPED_TRACE(command);
        args.command = command;
        args.topByMem = byMemory;
        err.str("");
        StopOnSecondMarkerBuf frames(start);
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        EXPECT_TRUE(frames.str().starts_with(std::string("\033[2J\033[H") + start)) << frames.str();
        EXPECT_TRUE(frames.str().ends_with(std::string("\n\033[2J\033[H") + start)) << frames.str();
    }
}

TEST_F(WatchFrameTest, SummaryFitsTheTerminalWithoutNotes) {
    setWindow(5, 20);
    args.command = "summary";
    args.iterations = 2;
    const std::string clear = "\033[2J\033[H";
    EXPECT_EQ(runOnTerminal(), ExitStatus::ok);
    EXPECT_TRUE(err.str().empty()) << err.str();
    ASSERT_TRUE(out.str().starts_with(clear)) << out.str();
    const auto second = out.str().find(clear, clear.size());
    ASSERT_NE(second, std::string::npos) << out.str();
    const auto frame = out.str().substr(clear.size(), second - clear.size());
    EXPECT_EQ(out.str(), clear + frame + clear + frame);
    EXPECT_EQ(std::ranges::count(frame, '\n'), 4) << frame;
    std::istringstream lines(frame);
    for (std::string line; std::getline(lines, line);) {
        EXPECT_LE(line.size(), 20U) << line;
    }
}

TEST_F(WatchFrameTest, TopColumnsWorkWithWatch) {
    mockProc.createCmdline(workerPid, {"python3", "worker.py"});
    args.command = "top";
    args.topByMem = true;
    args.selectedColumns = {"user", "cmdline"};
    const std::string start = "=== Top processes by resident memory ===\n";
    StopOnSecondMarkerBuf frames(start);
    const ScopedCoutBuf redirect(&frames);
    EXPECT_EQ(runOnTerminal(), ExitStatus::error);
    EXPECT_TRUE(frames.str().contains("USER") && frames.str().contains("CMDLINE")) << frames.str();
    EXPECT_TRUE(frames.str().contains("python3 worker.py")) << frames.str();

    // The command line takes the room that the columns behind it leave in the window, but at most 40 columns.
    mockProc.createCmdline(workerPid, {std::string(100, 'x')});
    args.selectedColumns = {"cmdline", "name", "state"};
    const auto memory = std::format("{:>13}", 300);
    const auto cpu = std::format("{:>7}", "0.0");
    const auto disk = std::format("{0:>13} {0:>13} {1}", "N/A", cpu);
    for (const auto& [windowWidth, metric, shown] : {
             std::tuple{75, memory, 11}, {75, cpu, 17}, {100, disk, 14},
             {200, memory, 39}, {200, cpu, 39}, {200, disk, 39},
         }) {
        SCOPED_TRACE(std::format("{} columns, {}", windowWidth, metric));
        args.topByMem = metric == memory;
        args.topByIo = metric == disk;
        args.sampleDurationMs = args.topByMem ? std::nullopt : std::optional{1};
        setWindow(24, static_cast<unsigned short>(windowWidth));
        StopOnSecondMarkerBuf screen("=== Top processes by ");
        const ScopedCoutBuf capture(&screen);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        const auto row = std::format("\n{:<8} {}  {}~ {:<25} R", workerPid, metric,
                                     std::string(static_cast<std::size_t>(shown), 'x'), "worker");
        EXPECT_TRUE(screen.str().contains(row)) << "Expected:" << row << "\nin:\n" << screen.str();
    }
}

TEST_F(WatchFrameTest, NarrowDiskRankingShowsTheColumnsInsteadOfTheCpuShare) {
    constexpr const char* longestName = "fifteen-letters";
    mockProc.buildProcess(workerPid).withName(longestName).withCmdline({std::string(100, 'x')}).withIoStats({}).create();
    args.command = "top";
    args.topByIo = true;
    args.sampleDurationMs = 1;
    const auto expectInWindow = [&](unsigned short windowWidth, const std::string& text) {
        setWindow(24, windowWidth);
        StopOnSecondMarkerBuf screen("=== Top processes by ");
        const ScopedCoutBuf capture(&screen);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        EXPECT_TRUE(screen.str().contains(text)) << "Expected in " << windowWidth << " columns:\n" << text << "in:\n" << screen.str();
    };
    const std::string rates = std::format("{:<8} {:>13} {:>13}", "PID", "Read B/s", "Write B/s");
    const std::string row = std::format("{:<8} {:>13} {:>13}", workerPid, 0, 0);
    expectInWindow(61, std::format("{}    CPU%  NAME\n{}     0.0  {}\n", rates, row, longestName));
    for (const unsigned short windowWidth : {60, 53}) {
        expectInWindow(windowWidth, std::format("disk I/O (1 ms sample) ===\n{}  NAME\n{}  {}\n", rates, row, longestName));
    }
    // The state takes 12 of the 22 columns that are left.
    args.selectedColumns = {"cmdline", "state"};
    expectInWindow(60, std::format("{}  {}~ R\n", row, std::string(8, 'x')));

    // An account takes 16 of the 31 columns that are left beside the CPU share.
    args.selectedColumns = {"user", "name"};
    expectInWindow(77, std::format("{}    CPU%  {:<15} NAME\n{}     0.0  {:<15} {}\n", rates, "USER", row, "N/A", longestName));
    expectInWindow(76, std::format("{}  {:<15} NAME\n{}  {:<15} {}\n", rates, "USER", row, "N/A", longestName));

    // A table that is not cut keeps every column.
    args.selectedColumns = {"user", "rss", "threads", "cmdline"};
    args.noTruncateCmdline = true;
    expectInWindow(60, std::format("{}    CPU%  USER ", rates));
    args.noTruncateCmdline = false;

    args.selectedColumns.clear();
    args.topByIo = false;
    expectInWindow(30, "    CPU%  NAME\n");
}

TEST_F(WatchFrameTest, TopFitsEveryRankingAfterSampling) {
    constexpr int processes = 30;
    for (int pid = parentPid; pid < parentPid + processes - 1; ++pid) {
        mockProc.buildProcess(pid).withName("idle").withIoStats({}).create();
    }
    mockProc.buildProcess(workerPid).withName("busy").withCmdline({"task:  busy"})
        .withStat({.pid = workerPid, .comm = "busy", .utime = hoursOfTicks})
        .withStatusField("VmRSS", "1000 kB").withIoStats({.readBytes = 10000}).create();
    args.command = "top";
    args.topCount = processes;
    args.selectedColumns = {"cmdline"};

    const auto check = [&](unsigned short rows, unsigned short cols, int noteRows) {
        SCOPED_TRACE(std::format("{}x{} {}", rows, cols, args.topByMem ? "memory" : args.topByIo ? "disk" : "CPU"));
        setWindow(rows, cols);
        const auto dir = analyzer.getProcPath() / std::to_string(workerPid);
        std::jthread change;
        if (args.topByIo) {
            change = serveFirstReads(dir / "io", MockProc::ProcIoStats{}.toString());
        } else if (!args.topByMem) {
            const auto idle = MockProc::ProcStatData{.pid = workerPid, .comm = "busy"}.toString();
            if (rows == 10) {
                setWindow(24, 80);
                change = serveFirstReads(dir / "stat", idle, 1, [] {
                    const winsize small{.ws_row = 10, .ws_col = 40, .ws_xpixel = 0, .ws_ypixel = 0};
                    EXPECT_EQ(::ioctl(STDOUT_FILENO, TIOCSWINSZ, &small), 0);
                });
            } else {
                change = serveFirstReads(dir / "stat", idle);
            }
        }
        const std::string clear = "\033[2J\033[H";
        StopOnSecondMarkerBuf screen(clear);
        const ScopedCoutBuf redirect(&screen);
        err.str("");
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        ASSERT_TRUE(screen.str().starts_with(clear) && screen.str().ends_with(clear));
        const auto frame = screen.str().substr(clear.size(), screen.str().size() - (2 * clear.size()));
        const int lines = rows - 1 - noteRows;
        EXPECT_EQ(std::ranges::count(frame, '\n'), lines) << frame;
        std::istringstream input(frame);
        std::string line;
        ASSERT_TRUE(std::getline(input, line));
        EXPECT_TRUE(line.starts_with("=== Top processes by ")) << frame;
        EXPECT_TRUE(line.contains(std::format("(+{} lines)", processes - (lines - 2)))) << frame;
        EXPECT_LE(line.size(), cols);
        ASSERT_TRUE(std::getline(input, line));
        EXPECT_TRUE(line.starts_with("PID ")) << frame;
        EXPECT_LE(line.size(), cols);
        ASSERT_TRUE(std::getline(input, line));
        EXPECT_TRUE(line.starts_with("200 ")) << frame;
        if (cols == 80) { EXPECT_TRUE(line.contains("task:  busy")) << frame; }
        do {
            EXPECT_LE(line.size(), cols) << line;
            if (cols == 40) { EXPECT_EQ(line.ends_with('~'), args.topByIo) << line; }
        } while (std::getline(input, line));
    };

    for (const auto& [byMemory, byIo] : {std::pair{false, false}, {false, true}, {true, false}}) {
        args.topByMem = byMemory;
        args.topByIo = byIo;
        check(10, 40, 0);
        check(24, 80, 0);
    }

    args.topByMem = false;
    args.topByIo = true;
    fs::remove(analyzer.getProcPath() / std::to_string(parentPid) / "io");
    {
        const ScopedStderrFd stderrFd(terminalFd());
        check(10, 40, 4);
        EXPECT_TRUE(err.view().starts_with("Note: some processes come last")) << err.str();
    }
    const utils::ScopedFd devNull(::open("/dev/null", O_WRONLY));
    ASSERT_GE(devNull.get(), 0);
    const ScopedStderrFd stderrFd(devNull.get());
    check(10, 40, 0);
    EXPECT_TRUE(err.view().starts_with("Note: some processes come last")) << err.str();
}

TEST_F(WatchFrameTest, TopKeepsFullTableOutsideSizedWatchAndWithWholeCommands) {
    setWindow(3, 20);
    args.command = "top";
    args.topByMem = true;
    args.selectedColumns = {"cmdline"};
    const std::string command(90, 'x');
    mockProc.createCmdline(workerPid, {command});
    const std::string clear = "\033[2J\033[H";
    const std::string heading = "=== Top processes by resident memory ===\n";
    const auto table = [&](const std::string& cmdline) {
        return heading + "PID           RSS (KB)  CMDLINE\n"
            "200                300  " + cmdline + "\n"
            "100                120  parent\n";
    };
    const auto full = table(std::string(39, 'x') + "~");
    args.watchIntervalSeconds.reset();
    EXPECT_EQ(runOnTerminal(), ExitStatus::ok);
    EXPECT_EQ(out.str(), full);

    args.watchIntervalSeconds = 0;
    {
        StopOnSecondMarkerBuf file("=== Top");
        const ScopedCoutBuf redirect(&file);
        EXPECT_EQ(runInFile(), ExitStatus::error);
        EXPECT_EQ(file.str(), full + "\n=== Top");
    }
    setWindow(0, 0);
    {
        StopOnSecondMarkerBuf unknown(clear);
        const ScopedCoutBuf redirect(&unknown);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        EXPECT_EQ(unknown.str(), clear + full + clear);
    }
    setWindow(3, 20);
    args.noTruncateCmdline = true;
    StopOnSecondMarkerBuf screen(clear);
    const ScopedCoutBuf redirect(&screen);
    EXPECT_EQ(runOnTerminal(), ExitStatus::error);
    EXPECT_EQ(screen.str(), clear + table(command) + clear);
}

TEST_F(WatchFrameTest, SystemFitsTheScreenAndUsesTheNewSizeOnTheNextFrame) {
    constexpr std::size_t longHostnameLen = 100;
    constexpr std::size_t longKernelLen = 150;
    constexpr std::size_t cpuStatEntries = 17; // total and 16 cores
    constexpr std::size_t interfaceCount = 12;
    constexpr unsigned short smallRows = 24;
    constexpr unsigned short smallCols = 80;
    constexpr unsigned short largeRows = 60;
    constexpr unsigned short largeCols = 200;
    constexpr int maxFlushes = 20; // more than two frames need

    populateSystemTree();
    mockProc.createFileAt("sys/kernel/hostname", std::string(longHostnameLen, 'h') + "\n");
    mockProc.createVersion(std::string(longKernelLen, 'x'));
    mockProc.createSystemStat(std::vector<MockProc::SystemStatData>(cpuStatEntries));
    mockProc.createFileAt("mounts", "/dev/test / ext4 rw 0 0\n");
    mockProc.createNetDev(makeInterfaces(interfaceCount));
    args.command = "system";
    args.sampleDurationMs = 25;
    setWindow(smallRows, smallCols);

    class Frames : public std::stringbuf {
    public:
        std::string first;
        int flushes = 0;
        bool emptyScreen = false;
        int sync() override {
            if (++flushes > maxFlushes) return -1;
            emptyScreen |= !view().ends_with('\n');
            if (!first.empty()) return -1; // stop after the second report
            first = str();
            str("");
            const winsize larger{.ws_row = largeRows, .ws_col = largeCols, .ws_xpixel = 0, .ws_ypixel = 0};
            return ::ioctl(STDOUT_FILENO, TIOCSWINSZ, &larger);
        }
    } frames;
    const ScopedCoutBuf redirect(&frames);
    EXPECT_EQ(runOnTerminal(), ExitStatus::error);
    EXPECT_FALSE(frames.emptyScreen) << "An empty screen appears before the report";
    const std::string clear = "\033[2J\033[H";
    const auto checkFrame = [&](std::string_view frame, int rows, std::size_t cols) {
        ASSERT_TRUE(frame.starts_with(clear)) << frame;
        frame.remove_prefix(clear.size());
        EXPECT_LT(std::ranges::count(frame, '\n'), rows) << frame;
        EXPECT_FALSE(frame.contains("\n\n")) << frame;
        std::istringstream lines{std::string(frame)};
        for (std::string line; std::getline(lines, line);) {
            EXPECT_LE(line.size(), cols) << line;
            EXPECT_FALSE(line.find_first_not_of('-') == std::string::npos) << line;
        }
        for (const auto* heading : {
                 "=== System Information ===", "=== Load Average ===", "=== CPU Usage (25 ms sample) ===",
                 "=== Memory (MiB) ===", "=== Disk Usage ===", "=== Network Interfaces ===",
                 "=== Network Interface Rates", "=== Disk I/O Stats ===", "=== Disk I/O Rates",
                 "=== System Activity ===", "=== System Activity Rates",
             }) {
            EXPECT_TRUE(frame.contains(heading)) << heading << '\n' << frame;
        }
    };
    checkFrame(frames.first, smallRows, smallCols);
    EXPECT_TRUE(frames.first.contains("(+")) << frames.first;
    EXPECT_TRUE(frames.first.contains("~\n")) << frames.first;

    checkFrame(frames.view(), largeRows, largeCols);
    EXPECT_TRUE(frames.view().contains(std::string(longHostnameLen, 'h'))) << frames.view();
    EXPECT_TRUE(frames.view().contains("Core 15:")) << frames.view();
    EXPECT_TRUE(frames.view().contains(std::string(longKernelLen, 'x'))) << frames.view();
    EXPECT_TRUE(frames.view().contains("eth11")) << frames.view();
    EXPECT_FALSE(frames.view().contains("(+")) << frames.view();
    EXPECT_FALSE(frames.view().contains('~')) << frames.view();
}

TEST_F(WatchFrameTest, SystemKeepsFullReportWithoutWatchInFileOrUnknownSize) {
    constexpr std::size_t interfaceCount = 12;
    constexpr unsigned short smallRows = 24;
    constexpr unsigned short smallCols = 80;

    populateSystemTree();
    mockProc.createNetDev(makeInterfaces(interfaceCount));
    args.command = "system";
    const std::string clear = "\033[2J\033[H";

    // Without --watch on a 24x80 terminal: full report, no screen clear.
    setWindow(smallRows, smallCols);
    args.watchIntervalSeconds.reset();
    EXPECT_EQ(runOnTerminal(), ExitStatus::ok);
    const std::string full = out.str();
    EXPECT_TRUE(full.contains("eth11")) << full;
    EXPECT_FALSE(full.contains(clear));

    // With --watch into a file: full report, byte for byte.
    args.watchIntervalSeconds = 0;
    StopOnSecondMarkerBuf file("=== System Information ===\n");
    {
        const ScopedCoutBuf redirect(&file);
        EXPECT_EQ(runInFile(), ExitStatus::error);
    }
    EXPECT_EQ(file.str(), full + "\n=== System Information ===\n");

    // With --watch on a terminal whose size is 0x0: full report after clear, byte for byte.
    setWindow(0, 0);
    StopOnSecondMarkerBuf unknown(clear);
    {
        const ScopedCoutBuf redirect(&unknown);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
    }
    EXPECT_EQ(unknown.str(), clear + full + clear);
}

TEST_F(WatchFrameTest, SystemReservesRowsForTerminalStderrErrors) {
    constexpr std::size_t cpuStatEntries = 17;
    constexpr std::size_t interfaceCount = 12;
    constexpr unsigned short smallRows = 24;
    constexpr unsigned short smallCols = 80;

    populateSystemTree(/*includeMeminfo=*/false);
    mockProc.createSystemStat(std::vector<MockProc::SystemStatData>(cpuStatEntries));
    mockProc.createNetDev(makeInterfaces(interfaceCount));
    args.command = "system";
    setWindow(smallRows, smallCols);

    class Screen : public StopOnSecondMarkerBuf {
    public:
        using StopOnSecondMarkerBuf::StopOnSecondMarkerBuf;
        std::string firstWrite;
        int sync() override {
            if (firstWrite.empty()) firstWrite = str();
            return 0;
        }
    };
    const std::string clear = "\033[2J\033[H";
    const auto checkRows = [&](int errorFd, int expected) {
        const ScopedStderrFd stderrFd(errorFd);
        Screen screen(clear);
        const ScopedCoutBuf redirect(&screen);
        EXPECT_EQ(runOnTerminal(), ExitStatus::error);
        const auto frame = screen.str().substr(clear.size(), screen.str().size() - (2 * clear.size()));
        EXPECT_EQ(std::ranges::count(frame, '\n'), expected) << frame;
        EXPECT_EQ(screen.firstWrite, clear + frame) << "The messages divide the report";
    };
    checkRows(terminalFd(), 22);
    EXPECT_TRUE(err.str().starts_with("Error reading memory: ")) << err.str();

    // Each disk error wraps onto a second row.
    mockProc.createMeminfo({.memTotalKb = 1048576});
    fs::remove(analyzer.getProcPath() / "diskstats");
    setWindow(smallRows, 40);
    checkRows(terminalFd(), 19);

    const utils::ScopedFd devNull(::open("/dev/null", O_WRONLY));
    ASSERT_GE(devNull.get(), 0);
    checkRows(devNull.get(), 23);

    setWindow(4, 40);
    checkRows(terminalFd(), 0);
}

TEST_F(WatchFrameTest, RepeatsTheNoteOnUnreadableCountersOnlyOnATerminal) {
    // Only the first frame can read the counters of the worker, and the third one ends the command.
    class FrameBuffer : public StopOnSecondMarkerBuf {
    public:
        explicit FrameBuffer(fs::path path) : StopOnSecondMarkerBuf("N/A     0.0  worker\n"), counters(std::move(path)) {}

        int sync() override {
            fs::remove(counters);
            return 0;
        }

    private:
        fs::path counters;
    };
    constexpr const char* counters = "read_bytes: 0\nwrite_bytes: 0\n";
    mockProc.createProcFile(parentPid, "io", counters);
    args.command = "top";
    args.topByIo = true;
    for (const auto& [onTerminal, notes] : {std::pair{true, 2}, {false, 1}}) {
        mockProc.createProcFile(workerPid, "io", counters);
        err.str("");
        {
            FrameBuffer frames(analyzer.getProcPath() / std::to_string(workerPid) / "io");
            const ScopedCoutBuf redirect(&frames);
            EXPECT_EQ(onTerminal ? runOnTerminal() : runInFile(), ExitStatus::error);
        }
        EXPECT_TRUE(err.str().starts_with("Note: ")) << err.str();
        EXPECT_EQ(std::ranges::count(err.str(), '\n'), notes + 1) << err.str(); // The last line names the full output.
    }
}

TEST_F(WatchFrameTest, FindsAnAccountThatIsMadeBetweenTwoFrames) {
    mockProc.buildProcess(300).withName("early").withStatusField("Uid", "100 100 100 100").create();
    args.command = "top";
    args.topByMem = true;
    args.user = "latecomer";
    args.iterations = 2;
    EXPECT_EQ(runInFile(), ExitStatus::ok);
    const std::string ranking = "=== Top processes by resident memory ===\nPID           RSS (KB)  NAME\n";
    EXPECT_EQ(out.str(), ranking + "\n" + ranking + "300                  0  early\n");
    EXPECT_EQ(err.str(), "Note: no account named 'latecomer' was found.\n");
}

TEST_F(WatchFrameTest, NoteOnAnUnknownAccountStandsBelowTheRanking) {
    args.command = "top";
    args.topByMem = true;
    args.user = "no such account";
    args.filtered = true;
    const std::string clear = "\033[2J\033[H";
    const std::string ranking = "=== Top filtered processes by resident memory ===\nPID           RSS (KB)  NAME\n";
    const std::string note = "Note: no account named 'no such account' was found.\n";
    const auto screen = [&](const char* betweenFrames, bool onTerminal) {
        StopOnSecondMarkerBuf text(betweenFrames);
        const ScopedCoutBuf redirect(&text);
        std::cerr.rdbuf(&text);
        EXPECT_EQ(onTerminal ? runOnTerminal() : runInFile(), ExitStatus::error);
        std::cerr.rdbuf(err.rdbuf()); // also clears the error
        return text.str();
    };
    // The third frame ends the command.
    EXPECT_EQ(screen("\n\033[2J", true), clear + ranking + note + clear + ranking + note + "\033[2J");
    EXPECT_EQ(screen("\n\n", false), ranking + note + "\n" + ranking + "\n");

    args.user.reset();
    args.name = "sixteen-letters!";
    const std::string nameNote = "Note: Linux cuts the names of user processes to 15 bytes. Look for a longer name with --cmdline.\n";
    EXPECT_EQ(screen("\n\033[2J", true), clear + ranking + nameNote + clear + ranking + nameNote + "\033[2J");
    EXPECT_EQ(screen("\n\n", false), ranking + nameNote + "\n" + ranking + "\n");

    const auto parsed = parseCommand({"top", "--mem", "--remote-addr", "--io"});
    ASSERT_TRUE(parsed);
    args = *parsed;
    args.watchIntervalSeconds = 0;
    const std::string addressNote = "Note: '--io' was taken as the text of --remote-addr.\n";
    EXPECT_EQ(screen("\n\033[2J", true), clear + ranking + addressNote + clear + ranking + addressNote + "\033[2J");
    EXPECT_EQ(screen("\n\n", false), ranking + addressNote + "\n" + ranking + "\n");

    const auto summary = parseCommand({"summary", "--user", "no such account"});
    ASSERT_TRUE(summary);
    args = *summary;
    EXPECT_EQ(runInFile(), ExitStatus::noMatch);
    const auto full = out.str();
    args.watchIntervalSeconds = 0;
    EXPECT_EQ(screen("\n=== Process Summary", false), full + note + "\n" + full + "\n=== Process Summary");

    // Leave three rows for the wrapped note and one for the cursor.
    setWindow(8, 20);
    const ScopedStderrFd stderrFd(terminalFd());
    const auto frames = screen("\n\033[2J", true);
    ASSERT_TRUE(frames.starts_with(clear) && frames.contains(note)) << frames;
    const auto frame = frames.substr(clear.size(), frames.find(note) - clear.size());
    EXPECT_EQ(frames, clear + frame + note + clear + frame + note + "\033[2J");
    EXPECT_EQ(std::ranges::count(frame, '\n'), 4) << frame;
    EXPECT_TRUE(frame.contains("Total processes: 0")) << frame;
    std::istringstream lines(frame);
    for (std::string line; std::getline(lines, line);) EXPECT_LE(line.size(), 20U) << line;
}

TEST_F(WatchFrameTest, RedirectedTopNotesSkippedProcessesWhenAccessChanges) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed";
    class FrameBuffer : public std::stringbuf {
    public:
        int sync() override {
            if (++frames == 1) {
                std::vector<unsigned> calls{SYS_readlinkat};
#ifdef SYS_readlink
                calls.push_back(SYS_readlink);
#endif
                if (!refuseSystemCalls(calls, EACCES)) ::_exit(2);
            }
            return frames < 3 ? 0 : -1;
        }

    private:
        int frames = 0;
    };
    args.command = "top";
    args.topByMem = true;
    args.name = "worker";
    mockProc.createSymlinkAt("200/cwd", "/mnt/backup");
    mockProc.createFdDir(workerPid, {{3, "/mnt/backup/log"}});
    for (const auto& [member, path, firstNote] : {
             std::tuple{&ParsedArguments::executablePathFilter, "/bin/worker", ""},
             {&ParsedArguments::executablePathFilter, "--brief", "Note: '--brief' was taken as the text of --exec-path.\n"},
             {&ParsedArguments::cwdFilter, "/mnt", ""},
             {&ParsedArguments::cwdRegexPattern, "backup$", ""},
             {&ParsedArguments::openFileFilter, "/mnt", ""},
             {&ParsedArguments::openFileRegexPattern, "log$", ""},
         }) {
        SCOPED_TRACE(path);
        args.*member = path;
        EXPECT_EXIT({
            FrameBuffer frames;
            const ScopedCoutBuf redirect(&frames);
            std::cerr.tie(nullptr); // Only the end of a frame should flush stdout.
            err.str("");
            const int result = runInFile();
            const auto notes = err.view().substr(0, err.view().find("Error:"));
            ::_exit(result == ExitStatus::error && notes.starts_with(std::string(firstNote) + "Note: some processes were skipped.")
                    && std::ranges::count(notes, '\n') == (*firstNote ? 2 : 1) ? 0 : 1);
        }, testing::ExitedWithCode(0), "");
        (args.*member).reset();
    }
}

TEST_F(WatchFrameTest, FailedTopSampleLeavesTheScreenIntact) {
    args.command = "top";
    ProcessAnalyzer missing(analyzer.getProcPath() / "absent");
    EXPECT_EQ(runOnTerminal(missing), ExitStatus::error);
    EXPECT_TRUE(err.str().starts_with("Error sampling process CPU usage: ")) << err.str();
    EXPECT_TRUE(out.str().empty()) << out.str();
}

TEST_F(WatchFrameTest, SystemEndsWhenItCanReadNoSection) {
    args.command = "system";
    args.sampleDurationMs = 1;
    setWindow(24, 80);
    ProcessAnalyzer missing(analyzer.getProcPath() / "absent");
    EXPECT_EQ(runOnTerminal(missing), ExitStatus::error);
}

TEST_F(WatchFrameTest, EmptyProcFolderStopsWatchAndLeavesScreenIntact) {
    MockProc emptyProc{"empty_watch_proc"};
    ProcessAnalyzer empty(emptyProc.getPath());
    for (const auto* command : {"top", "summary"}) {
        SCOPED_TRACE(command);
        args.command = command;
        args.topByMem = args.command == "top";
        err.str("");
        EXPECT_EQ(runOnTerminal(empty), ExitStatus::error);
        EXPECT_EQ(err.str(), "Error: no process can be read in " + emptyProc.getPath() + ". Is it mounted?\n");
        EXPECT_TRUE(out.str().empty()) << out.str();
    }
}

TEST_F(WatchFrameTest, WatchSurvivesNoMatchAndStopsOnFailure) {
    class BreakProcOnFlushBuf : public std::stringbuf {
    public:
        explicit BreakProcOnFlushBuf(ProcessAnalyzer& target) : source(target) {}

    protected:
        int sync() override {
            source = ProcessAnalyzer(source.getProcPath() / "absent");
            return 0;
        }

    private:
        ProcessAnalyzer& source;
    };
    const auto check = [&](std::string_view firstReport) {
        analyzer = ProcessAnalyzer(mockProc.getPath());
        err.str("");
        BreakProcOnFlushBuf buffer(analyzer);
        const ScopedCoutBuf redirect(&buffer);
        EXPECT_EQ(runInFile(), ExitStatus::error);
        EXPECT_TRUE(buffer.view().starts_with(firstReport)) << buffer.str();
        EXPECT_TRUE(err.str().starts_with("Error reading process snapshot: ")) << err.str();
    };
    args.command = "top";
    args.topByMem = true;
    args.name = "absent";
    check("=== Top processes by resident memory ===\n");

    // A failure on the last report outweighs a match on the first.
    args.command = "summary";
    args.topByMem = false;
    args.name = "worker";
    args.iterations = 2;
    check("=== Process Summary ===\nTotal processes:  1\n");
}

TEST_F(WatchFrameTest, WatchIterationsStopAfterFirstWriteError) {
    class FailFirstFlushBuf : public std::stringbuf {
    public:
        explicit FailFirstFlushBuf(ProcessAnalyzer& target) : source(target) {}

    protected:
        int sync() override {
            source = ProcessAnalyzer(source.getProcPath() / "absent");
            return -1;
        }

    private:
        ProcessAnalyzer& source;
    };
    for (const auto& [command, byMemory] : {std::pair{"summary", false}, {"top", true}}) {
        SCOPED_TRACE(command);
        analyzer = ProcessAnalyzer(mockProc.getPath());
        args.command = command;
        args.topByMem = byMemory;
        args.iterations = 3;
        err.str("");
        FailFirstFlushBuf buffer(analyzer);
        const ScopedCoutBuf redirect(&buffer);
        EXPECT_EQ(runInFile(), ExitStatus::error);
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
        EXPECT_EQ(std::ranges::count(err.str(), '\n'), 1) << err.str();
    }
}

TEST_F(WatchFrameTest, ReportWithoutWatchLeavesTheScreenIntact) {
    populateSystemTree();
    args.watchIntervalSeconds.reset();
    for (const auto& [command, byMemory] : std::to_array<std::pair<const char*, bool>>({
             {"system", false}, {"top", false}, {"top", true}, {"summary", false},
         })) {
        SCOPED_TRACE(command);
        out.str("");
        args.command = command;
        args.topByMem = byMemory;
        EXPECT_EQ(runOnTerminal(), 0);
        EXPECT_TRUE(out.str().starts_with("=== ")) << out.str();
    }
}

TEST_F(CliCommandsTest, WatchIterationsCountReportsAndRememberMatches) {
    class Frames : public std::stringbuf {
    public:
        explicit Frames(MockProc& mock) : proc(mock) {}

        int sync() override {
            if (++flushes > 4) return -1; // Stop a watch that missed its limit.
            proc.createStat(workerPid, {.pid = workerPid, .comm = flushes == 1 ? "brief" : "worker",
                                        .ppid = flushes == 1 ? parentPid : 1});
            return 0;
        }

    private:
        MockProc& proc;
        int flushes = 0;
    };
    populateSystemTree();
    mockProc.buildProcess(300).withName("other").create();
    const StdoutFdCapture captureFd;
    const auto check = [&](std::vector<std::string> words, int status, int lines) {
        SCOPED_TRACE(testing::PrintToString(words));
        words.insert(words.end(), {"--watch", "--iterations", "3", "-o", "ndjson"});
        auto parsed = parseCommand(words);
        ASSERT_TRUE(parsed);
        parsed->watchIntervalSeconds = 0;
        Frames frames(mockProc);
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runCommand(*parsed, analyzer), status) << err.str();
        EXPECT_EQ(std::ranges::count(frames.view(), '\n'), lines) << frames.str();
        EXPECT_EQ(frames.view().ends_with("}\n"), lines != 0) << frames.str();
        if (parsed->command == "summary") {
            EXPECT_EQ(frames.view().contains(R"("process_count": 1,)"), status == ExitStatus::ok) << frames.str();
        }
    };
    check({"system", "--sample", "1"}, ExitStatus::ok, 3);
    check({"top", "--mem", "--count", "2"}, ExitStatus::ok, 6);
    // Only the middle report matches "brief". Empty rankings write no lines.
    check({"top", "--mem", "--name", "brief"}, ExitStatus::ok, 1);
    check({"top", "--mem", "--name", "absent"}, ExitStatus::noMatch, 0);
    check({"summary", "--name", "brief"}, ExitStatus::ok, 3);
    check({"summary", "--name", "absent"}, ExitStatus::noMatch, 3);
    check({"top", "--mem", "--subtree", "100"}, ExitStatus::ok, 4);
    check({"summary", "--name", "brief", "--subtree", "100"}, ExitStatus::ok, 3);
}

TEST_F(CliCommandsTest, WatchIterationsWaitOnlyBetweenReports) {
    args.command = "summary";
    const auto full = commandOutput(analyzer.getProcPath(), args);
    const StdoutFdCapture captureFd;
    const auto twice = full + "\n" + full;
    for (const int count : {1, 2}) {
        const auto parsed = parseCommand({"summary", "--watch", "1", "--iterations", std::to_string(count)});
        ASSERT_TRUE(parsed);
        std::chrono::steady_clock::duration elapsed{};
        const auto waitsBetweenReports = [&] {
            StopOnSecondMarkerBuf frames("\n=== Process Summary");
            const ScopedCoutBuf redirect(&frames);
            const auto start = std::chrono::steady_clock::now();
            EXPECT_EQ(runCommand(*parsed, analyzer), ExitStatus::ok);
            elapsed = std::chrono::steady_clock::now() - start;
            EXPECT_EQ(frames.str(), count == 1 ? full : twice);
            EXPECT_GE(elapsed, std::chrono::seconds(count - 1));
            return elapsed < std::chrono::seconds(count);
        };
        // A busy machine can delay a frame.
        EXPECT_TRUE(waitsBetweenReports() || waitsBetweenReports() || waitsBetweenReports())
            << count << " reports took " << std::chrono::floor<std::chrono::milliseconds>(elapsed);
    }
}

TEST_F(CliCommandsTest, WatchTakesTheWholeSample) {
    class Frames : public std::stringbuf {
        int flushes = 0;
        int sync() override { return ++flushes < 2 ? 0 : -1; }
    } frames;
    // One tick in the first sample is less than one percent of a CPU, but more than nothing.
    mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .utime = 1});
    const auto firstRead = serveFirstReads(analyzer.getProcPath() / "200/stat",
                                           MockProc::ProcStatData{.pid = workerPid, .comm = "worker"}.toString());
    args.command = "top";
    args.outputFormat = "ndjson";
    args.topCount = 1;
    args.watchIntervalSeconds = 1;
    args.sampleDurationMs = 1200;
    const auto start = std::chrono::steady_clock::now();
    {
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    }
    EXPECT_GE(std::chrono::steady_clock::now() - start, std::chrono::milliseconds(2400));
    EXPECT_TRUE(std::regex_match(frames.str(), std::regex(R"(.*"pid": 200, "cpu_percent": 0\.\d\d.*\n.*"pid": 100,.*\n)"))) << frames.str();
}

TEST_F(CliCommandsTest, WatchFlushesAFrameBeforeThePause) {
    using Clock = std::chrono::steady_clock;
    class FrameBuffer : public StopOnSecondMarkerBuf {
    public:
        using StopOnSecondMarkerBuf::StopOnSecondMarkerBuf;
        Clock::time_point written;
        std::optional<Clock::time_point> flushed;
        std::optional<Clock::time_point> nextFrame;

        int sync() override {
            if (!flushed) flushed = Clock::now();
            return 0;
        }

        int_type overflow(int_type ch) override {
            if (!flushed) written = Clock::now();
            if (ch == '\n' && str().ends_with('\n')) nextFrame = Clock::now();
            return StopOnSecondMarkerBuf::overflow(ch);
        }
    };
    args.command = "top";
    args.topByMem = true;
    args.watchIntervalSeconds = 2;
    FrameBuffer buffer("=== Top processes by resident memory ===\n");
    Clock::time_point start;
    int result = 0;
    {
        const StdoutFdCapture captureFd; // Only outside a terminal an empty line separates the frames.
        const ScopedCoutBuf redirect(&buffer);
        start = Clock::now();
        result = runCommand(args, analyzer);
    }
    EXPECT_EQ(result, ExitStatus::error);

    ASSERT_TRUE(buffer.flushed);
    ASSERT_TRUE(buffer.nextFrame);
    const auto pauseEnd = start + std::chrono::seconds(2);
    EXPECT_GE(*buffer.nextFrame, pauseEnd);
    // On a busy machine the first frame can take the whole interval.
    EXPECT_TRUE(*buffer.flushed < pauseEnd || buffer.written >= pauseEnd);
}

TEST_F(CliCommandsTest, WatchCountsFromStartToStart) {
    using Clock = std::chrono::steady_clock;
    static constexpr std::chrono::milliseconds firstFrameTime{2100};
    static constexpr std::chrono::milliseconds secondFrameTime{300};
    // The first frame takes longer than two intervals, and the third is the last.
    class FrameBuffer : public std::stringbuf {
    public:
        std::vector<Clock::time_point> flushes;

    protected:
        int sync() override {
            if (flushes.empty()) std::this_thread::sleep_for(firstFrameTime);
            else if (flushes.size() == 1) std::this_thread::sleep_for(secondFrameTime);
            flushes.push_back(Clock::now());
            return flushes.size() < 3 ? 0 : -1;
        }
    };
    args.command = "top";
    args.topByMem = true;
    args.watchIntervalSeconds = 1;
    const auto isPaced = [&] {
        FrameBuffer frames;
        int result = 0;
        {
            const StdoutFdCapture captureFd;
            const ScopedCoutBuf redirect(&frames);
            result = runCommand(args, analyzer);
        }
        EXPECT_EQ(result, ExitStatus::error);
        EXPECT_GE(frames.flushes.size(), 3U);
        // The second frame starts at once. Its work counts towards the next interval.
        return frames.flushes.size() >= 3
            && frames.flushes[1] - frames.flushes[0] < std::chrono::seconds(1)
            && frames.flushes[2] - frames.flushes[0] >= std::chrono::seconds(1)
            && frames.flushes[2] - frames.flushes[1] < std::chrono::seconds(1);
    };
    // A busy machine can delay a frame.
    EXPECT_TRUE(isPaced() || isPaced() || isPaced());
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
            proc.createSocketTable(workerPid, "tcp",
                "header\n0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
            return 0;
        }

    private:
        MockProc& proc;
        bool changed = false;
    };
    args.watchIntervalSeconds = 0;
    const StdoutFdCapture captureFd;
    for (const auto& [command, byMemory, name, value] : {
             std::tuple{"system", false, "", "87.65"}, {"top", false, "", "newcomer"},
             {"top", false, "newcomer", "newcomer"}, {"top", true, "newcomer", "newcomer"},
             {"summary", false, "newcomer", "\n\n=== Process Summary (filtered) ===\nTotal processes:  1\n"},
         }) {
        SCOPED_TRACE(std::format("{} {} {}", command, byMemory ? "--mem" : "", name));
        populateSystemTree();
        fs::remove_all(fs::path(mockProc.getPath()) / std::to_string(newPid));
        args.command = command;
        args.topByMem = byMemory;
        if (*name != '\0') args.name = name;
        args.filtered = args.name.has_value();
        FrameBuffer frames(mockProc);
        const ScopedCoutBuf redirect(&frames);
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
        EXPECT_TRUE(frames.str().contains(value)) << frames.str();
        if (args.command == "summary") {
            EXPECT_TRUE(frames.view().starts_with("=== Process Summary (filtered) ===\nTotal processes:  0\n")) << frames.str();
        }
    }

    mockProc.createFdDir(workerPid, {{3, "socket:[10001]"}});
    mockProc.createSocketTable(workerPid, "tcp", "header\n");
    const auto parsed = parseCommand({"top", "--net-state", "listen", "--sample=1", "--watch"});
    ASSERT_TRUE(parsed);
    args = *parsed;
    args.watchIntervalSeconds = 0;
    FrameBuffer frames(mockProc);
    const ScopedCoutBuf redirect(&frames);
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
    const std::string heading = "=== Top filtered processes by CPU (1 ms sample) ===\nPID         CPU%  NAME\n";
    EXPECT_EQ(frames.str(), heading + "\n" + heading + "200          0.0  worker\n");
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
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::error);
        EXPECT_TRUE(err.str().starts_with("Error: cannot write the output")) << err.str();
        EXPECT_FALSE(frames.str().contains('\033')) << frames.str();
        EXPECT_TRUE(frames.str().starts_with(title)) << frames.str();
        EXPECT_TRUE(frames.str().ends_with("\n\n" + title)) << frames.str();
        EXPECT_FALSE(frames.str().ends_with("\n\n\n" + title)) << frames.str();
    }
}

TEST_F(CliCommandsTest, TopByMemoryRanksAndLimitsResults) {
    args.command = "top";
    args.outputFormat = "json";
    args.topByMem = true;

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 200, \"rss_kb\": 300, \"name\": \"worker\"}, "
                         "{\"pid\": 100, \"rss_kb\": 120, \"name\": \"parent\"}]\n");

    out.str("");
    args.outputFormat.reset();
    args.topCount = 1;
    expectSuccess();
    EXPECT_EQ(out.str(),
        "=== Top processes by resident memory ===\n"
        "PID           RSS (KB)  NAME\n"
        "200                300  worker\n");
}

TEST_F(CliCommandsTest, TopByMemoryFiltersByPid) {
    args.command = "top";
    args.outputFormat = "json";
    args.topByMem = true;
    args.topCount = 1;
    args.pid = parentPid;

    expectSuccess();

    EXPECT_EQ(out.str(), "[{\"pid\": 100, \"rss_kb\": 120, \"name\": \"parent\"}]\n");

    mockProc.buildProcess(300).withStatusField("VmRSS", "500 kB").create();
    const auto list = parseCommand({"top", "--mem", "-p", "100,200", "--count", "1", "-o", "json"});
    ASSERT_TRUE(list);
    EXPECT_EQ(commandOutput(mockProc.getPath(), *list), "[{\"pid\": 200, \"rss_kb\": 300, \"name\": \"worker\"}]\n");
}

TEST_F(CliCommandsTest, TopByMemoryDoesNotOpenOtherProcesses) {
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    const auto otherStat = analyzer.getProcPath() / std::to_string(workerPid) / "stat";
    ASSERT_GE(::inotify_add_watch(events.get(), otherStat.c_str(), IN_OPEN), 0);
    for (const auto* value : {"100", "100,100"}) {
        const auto parsed = parseCommand({"top", "--mem", "--pid", value});
        ASSERT_TRUE(parsed);
        args = *parsed;
        expectSuccess();
    }

    inotify_event event{};
    ASSERT_EQ(::read(events.get(), &event, sizeof(event)), -1);
    EXPECT_EQ(errno, EAGAIN);

    const auto list = parseCommand({"top", "--mem", "--pid", "100,999"});
    ASSERT_TRUE(list);
    EXPECT_EQ(runCommand(*list, analyzer), ExitStatus::ok);
    EXPECT_GT(::read(events.get(), &event, sizeof(event)), 0);
}

TEST_F(CliCommandsTest, TopByIoShowsUnreadableCountersLast) {
    mockProc.createProcFile(workerPid, "io", "read_bytes: 0\nwrite_bytes: 0\n");
    args.command = "top";
    args.topByIo = true;
    const std::string note = "Note: some processes come last because their disk I/O cannot be read. "
                             "For those of other users, this needs root (CAP_SYS_PTRACE and CAP_DAC_READ_SEARCH).\n";

    // A high CPU share must still show up, without moving the parent ahead of the worker.
    mockProc.createStat(parentPid, {.pid = parentPid, .comm = "parent", .utime = hoursOfTicks});
    {
        const auto first = serveFirstReads(analyzer.getProcPath() / "100/stat",
                                           MockProc::ProcStatData{.pid = parentPid, .comm = "parent"}.toString());
        EXPECT_EQ(runCommand(args, analyzer), 0);
    }
    EXPECT_TRUE(err.str().starts_with(note)) << err.str();
    EXPECT_TRUE(std::regex_search(out.str(), std::regex(
        R"(0             0     0\.0  worker\n100                N/A           N/A +[1-9]\d*\.\d  parent\n$)"))) << out.str();

    out.str("");
    err.str("");
    args.outputFormat = "json";
    {
        const auto second = serveFirstReads(analyzer.getProcPath() / "100/stat",
                                            MockProc::ProcStatData{.pid = parentPid, .comm = "parent"}.toString());
        EXPECT_EQ(runCommand(args, analyzer), 0);
    }
    EXPECT_TRUE(err.str().starts_with(note)) << err.str();
    std::smatch match;
    const auto json = out.str();
    ASSERT_TRUE(std::regex_match(json, match, std::regex(
        R"re(\[\{"pid": 200, "read_bytes_per_sec": 0, "write_bytes_per_sec": 0, "cpu_percent": 0, "name": "worker"\}, )re"
        R"re(\{"pid": 100, "read_bytes_per_sec": null, "write_bytes_per_sec": null, "cpu_percent": ([0-9.eE+-]+), "name": "parent"\}\]\n)re"))) << json;
    EXPECT_GT(std::stod(match[1]), 0.0) << json;

    // The note matters most when the limit hides these processes.
    out.str("");
    err.str("");
    args.topCount = 1;
    EXPECT_EQ(runCommand(args, analyzer), 0);
    EXPECT_TRUE(err.str().starts_with(note)) << err.str();
    EXPECT_EQ(std::ranges::count(out.str(), '{'), 1) << out.str();

    err.str("");
    const auto list = parseCommand({"top", "--io", "--pid=999,200", "--sample=1", "-o", "json"});
    ASSERT_TRUE(list);
    EXPECT_EQ(commandOutput(mockProc.getPath(), *list),
              "[{\"pid\": 200, \"read_bytes_per_sec\": 0, \"write_bytes_per_sec\": 0, "
              "\"cpu_percent\": 0, \"name\": \"worker\"}]\n");
    EXPECT_TRUE(err.str().empty()) << err.str();

    err.str("");
    mockProc.createProcFile(parentPid, "io", "read_bytes: 0\nwrite_bytes: 0\n");
    expectSuccess(); // no note
}

TEST_F(CliCommandsTest, TopByIoBreaksTiesByPidNotCpu) {
    mockProc.createStat(workerPid, {.pid = workerPid, .comm = "worker", .utime = hoursOfTicks});
    args.command = "top";
    args.topByIo = true;
    args.sampleDurationMs = 510;
    args.outputFormat = "json";
    const std::string none = "read_bytes: 0\nwrite_bytes: 0\n";
    const std::string reader = "read_bytes: 1\nwrite_bytes: 0\n";
    const std::string writer = "read_bytes: 0\nwrite_bytes: 1\n";
    // One byte is one byte per second in any sample between half a second and one.
    for (const auto& [parent, worker] : {std::pair{reader, writer}, std::pair{writer, reader}}) {
        mockProc.createProcFile(parentPid, "io", parent);
        mockProc.createProcFile(workerPid, "io", worker);
        out.str("");
        {
            const auto parentIo = serveFirstReads(analyzer.getProcPath() / "100/io", none);
            const auto workerIo = serveFirstReads(analyzer.getProcPath() / "200/io", none);
            const auto workerStat = serveFirstReads(analyzer.getProcPath() / "200/stat",
                                                    MockProc::ProcStatData{.pid = workerPid, .comm = "worker"}.toString());
            const auto start = std::chrono::steady_clock::now();
            expectSuccess();
            if (std::chrono::steady_clock::now() - start > std::chrono::seconds(1)) GTEST_SKIP() << "A pause can make the rates differ.";
        }
        std::smatch match;
        const auto json = out.str();
        ASSERT_TRUE(std::regex_match(json, match, std::regex(
            R"re(\[\{"pid": 100, "read_bytes_per_sec": [01], "write_bytes_per_sec": [01], "cpu_percent": 0, "name": "parent"\}, )re"
            R"re(\{"pid": 200, "read_bytes_per_sec": [01], "write_bytes_per_sec": [01], "cpu_percent": ([0-9.eE+-]+), "name": "worker"\}\]\n)re"))) << json;
        EXPECT_GT(std::stod(match[1]), 0.0) << json;
    }
}

TEST_F(CliCommandsTest, TopWithoutMatchesExitsNoMatch) {
    args.command = "top";
    args.name = "absent";
    args.filtered = true;
    for (const auto& [byMem, byIo, asJson, expected] : {
             std::tuple{true, false, false, "=== Top filtered processes by resident memory ===\nPID           RSS (KB)  NAME\n"},
             std::tuple{true, false, true, "[]\n"},
             std::tuple{false, false, false, "=== Top filtered processes by CPU (500 ms sample) ===\nPID         CPU%  NAME\n"},
             std::tuple{false, false, true, "[]\n"},
             std::tuple{false, true, false, "=== Top filtered processes by disk I/O (500 ms sample) ===\n"
                                            "PID           Read B/s     Write B/s    CPU%  NAME\n"},
             std::tuple{false, true, true, "[]\n"},
         }) {
        SCOPED_TRACE(expected);
        args.topByMem = byMem;
        args.topByIo = byIo;
        if (asJson) args.outputFormat = "json";
        else args.outputFormat.reset();
        out.str("");
        err.str("");
        EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
        EXPECT_EQ(out.str(), expected);
        EXPECT_TRUE(err.str().empty()) << err.str();
        if (asJson) {
            args.outputFormat = "ndjson";
            out.str("");
            EXPECT_EQ(runCommand(args, analyzer), ExitStatus::noMatch);
            EXPECT_TRUE(out.str().empty()) << out.str();
        }
    }
}

} // namespace
