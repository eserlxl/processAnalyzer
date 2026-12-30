// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/summary.h"
#include "analyzer/process_model.h"

#include <cstddef>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace process_analyzer;

namespace {
ProcessInfo makeProc(const std::string& state, long threads, long long rss, long long vm) {
    ProcessInfo info;
    info.state = state;
    info.threadCount = threads;
    info.residentMemoryKB = rss;
    info.virtualMemoryKB = vm;
    return info;
}
} // namespace

// The rollup totals equal the sum over the input set, and the by-state map
// counts each state.
TEST(SummaryTest, AggregatesCountsAndTotals) {
    const std::vector<ProcessInfo> procs = {
        makeProc("S", 2, 100, 1000),
        makeProc("R", 1, 50, 500),
        makeProc("S", 3, 25, 250),
        makeProc("T", 1, 0, 0), // stopped
        makeProc("t", 1, 0, 0), // stopped by a debugger
    };
    const ProcessSummary s = summarizeProcesses(procs);

    EXPECT_EQ(s.processCount, 5U);
    EXPECT_EQ(s.totalThreads, 8);
    EXPECT_EQ(s.totalResidentMemoryKB, 175);
    EXPECT_EQ(s.totalVirtualMemoryKB, 1750);
    EXPECT_EQ(s.countByState, (std::map<std::string, std::size_t>{{"R", 1}, {"S", 2}, {"T", 1}, {"t", 1}}));
    EXPECT_EQ(s.zombieCount, 0U);
}

// Zombie processes (state "Z") are counted both in the by-state map and the
// dedicated zombie tally.
TEST(SummaryTest, CountsZombies) {
    const std::vector<ProcessInfo> procs = {
        makeProc("Z", 1, 0, 0),
        makeProc("Z", 1, 0, 0),
        makeProc("S", 1, 0, 0),
    };
    const ProcessSummary s = summarizeProcesses(procs);

    EXPECT_EQ(s.zombieCount, 2U);
    EXPECT_EQ(s.countByState.at("Z"), 2U);
}

// An empty population is all zeros with no states.
TEST(SummaryTest, EmptySetIsAllZero) {
    const ProcessSummary s = summarizeProcesses({});

    EXPECT_EQ(s.processCount, 0U);
    EXPECT_EQ(s.totalThreads, 0);
    EXPECT_EQ(s.totalResidentMemoryKB, 0);
    EXPECT_EQ(s.zombieCount, 0U);
    EXPECT_TRUE(s.countByState.empty());
}

TEST(SummaryTest, PrintsCompleteJsonForTwoStates) {
    const std::vector<ProcessInfo> procs = {
        makeProc("Z", 2, 100, 1000),
        makeProc("R", 1, 50, 500),
    };
    const std::string expected = "{\"process_count\": 2, \"by_state\": {\"R\": 1, \"Z\": 1}, \"zombie_count\": 1, "
                                 "\"total_threads\": 3, \"total_rss_kb\": 150, \"total_vm_kb\": 1500}\n";
    const ProcessSummary summary = summarizeProcesses(procs);

    testing::internal::CaptureStdout();
    printProcessSummary(summary, /*asJson=*/true);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), expected);

    std::ostringstream stream;
    testing::internal::CaptureStdout();
    printProcessSummary(summary, /*asJson=*/true, "", stream);
    EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
    EXPECT_EQ(stream.str(), expected);
}

TEST(SummaryTest, MemoryTotalsExceedSigned32Bits) {
    constexpr long long rss = 1'100'000'000;
    constexpr long long vm = 1'200'000'000;
    const auto summary = summarizeProcesses({makeProc("S", 1, rss, vm), makeProc("R", 1, rss, vm)});

    EXPECT_EQ(summary.totalResidentMemoryKB, 2 * rss);
    EXPECT_EQ(summary.totalVirtualMemoryKB, 2 * vm);

    testing::internal::CaptureStdout();
    printProcessSummary(summary, /*asJson=*/true);
    printProcessSummary(summary, /*asJson=*/false);
    const auto out = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(out.contains("\"total_rss_kb\": 2200000000, \"total_vm_kb\": 2400000000}\n")) << out;
    EXPECT_TRUE(out.ends_with("Total RSS:        2200000000 KB (2148437 MiB)\nTotal VM:         2400000000 KB (2343750 MiB)\n")) << out;
}

TEST(SummaryTest, JsonRepairsInvalidUtf8InStateKeys) {
    const auto summary = summarizeProcesses({makeProc("\xFF", 1, 0, 0)});
    testing::internal::CaptureStdout();
    printProcessSummary(summary, /*asJson=*/true);
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_EQ(out, "{\"process_count\": 1, \"by_state\": {\"\uFFFD\": 1}, \"zombie_count\": 0, "
                   "\"total_threads\": 1, \"total_rss_kb\": 0, \"total_vm_kb\": 0}\n");
}

TEST(SummaryTest, PrintsCompleteTextReport) {
    const std::vector<ProcessInfo> procs = {
        makeProc("S", 2, 51200, 102400),
        makeProc("S", 4, 51200, 102400),
        makeProc("Z", 1, 0, 0),
    };
    const auto savedFlags = std::cout.setf(std::ios::internal, std::ios::adjustfield);
    const auto flagsBefore = std::cout.flags();
    testing::internal::CaptureStdout();
    printProcessSummary(summarizeProcesses(procs), /*asJson=*/false);
    EXPECT_EQ(testing::internal::GetCapturedStdout(),
              "=== Process Summary ===\n"
              "Total processes:  3\n"
              "\nBy state:\n"
              "  S     2\n"
              "  Z     1\n"
              "\nZombies:          1\n"
              "Total threads:    7\n"
              "Total RSS:        102400 KB (100 MiB)\n"
              "Total VM:         204800 KB (200 MiB)\n");
    EXPECT_EQ(std::cout.flags(), flagsBefore);
    std::cout.flags(savedFlags);
}
