// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/testing_framework.h" // For MockProc

#include <chrono>
#include <ctime>
#include <filesystem>
#include <generator>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace process_analyzer;

class StreamTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_stream_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kPidA = 10;
    static constexpr int kPidB = 20;

    void SetUp() override {
        mockProc->buildProcess(kPidA).withName("alpha").withParent(1).create();
        mockProc->buildProcess(kPidB).withName("bravo").withParent(1).create();
    }
};

TEST_F(StreamTest, ProcessStreamsYieldBuiltProcesses) {
    constexpr int latePid = 30;
    auto processes = analyzer.streamProcesses();
    auto queriedProcesses = analyzer.streamQueryProcesses();
    mockProc->buildProcess(latePid).withName("charlie").withParent(1).create();

    for (auto* stream : {&processes, &queriedProcesses}) {
        std::vector<pid_t> pids;
        for (const auto& info : *stream) {
            pids.push_back(info.pid);
        }
        EXPECT_EQ(pids, (std::vector<pid_t>{kPidA, kPidB, latePid}));
    }
}

TEST_F(StreamTest, SkipsAProcessWithoutARecord) {
    mockProc->createProcFile(kPidA, "stat", std::to_string(kPidA) + " (alpha\n");

    const auto checkRecords = [](const char* streamName, std::generator<ProcessInfo> records) {
        SCOPED_TRACE(streamName);
        std::vector<pid_t> pids;
        for (const auto& info : records) {
            pids.push_back(info.pid);
        }
        EXPECT_EQ(pids, std::vector<pid_t>{kPidB});
    };

    checkRecords("streamProcesses", analyzer.streamProcesses());
    checkRecords("streamQueryProcesses", analyzer.streamQueryProcesses());
}

TEST_F(StreamTest, ReadsEachRecordWhenItIsAskedFor) {
    const auto checkRecords = [this](const char* streamName, std::generator<ProcessInfo> records,
                                     const char* newName) {
        SCOPED_TRACE(streamName);
        auto it = records.begin();
        ASSERT_NE(it, records.end());
        ASSERT_EQ((*it).pid, kPidA);

        mockProc->createStat(kPidB, {.pid = kPidB, .comm = newName, .ppid = 1});
        ++it;
        ASSERT_NE(it, records.end());
        const auto& second = *it;
        EXPECT_EQ(second.pid, kPidB);
        EXPECT_EQ(second.name, newName);
    };

    checkRecords("streamProcesses", analyzer.streamProcesses(), "charlie");
    checkRecords("streamQueryProcesses", analyzer.streamQueryProcesses(), "delta");
}

TEST_F(StreamTest, ElapsedTimeBelongsToTheMomentOfEachRecord) {
    static constexpr std::time_t bootTime = 1700000000; // The records start with the system.
    mockProc->createFileAt("stat", "btime " + std::to_string(bootTime) + "\n");

    const auto checkElapsedTime = [](const char* streamName, std::generator<ProcessInfo> records) {
        SCOPED_TRACE(streamName);
        constexpr auto pause = std::chrono::milliseconds(1100);
        auto it = records.begin();
        ASSERT_NE(it, records.end());
        const auto& first = *it;
        ASSERT_TRUE(first.startTimeKnown);
        EXPECT_EQ(first.startTimeUnix, bootTime);
        const auto firstElapsedSeconds = first.elapsedSeconds;

        std::this_thread::sleep_for(pause);
        ++it;
        ASSERT_NE(it, records.end());
        const auto& second = *it;
        ASSERT_TRUE(second.startTimeKnown);
        ASSERT_EQ(second.startTimeUnix, bootTime);
        EXPECT_GT(second.elapsedSeconds, firstElapsedSeconds);
        // A busy machine can take its time between the two readings.
        const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        EXPECT_LE(second.startTimeUnix + second.elapsedSeconds, now);
        EXPECT_GE(second.startTimeUnix + second.elapsedSeconds, now - 60);
    };

    checkElapsedTime("streamProcesses", analyzer.streamProcesses());
    checkElapsedTime("streamQueryProcesses", analyzer.streamQueryProcesses());
}

// A filesystem error (procPath is a regular file, not a directory) must end
// the stream gracefully rather than throwing out of the coroutine.
TEST_F(StreamTest, StreamProcessesOnNonDirectoryYieldsNothingWithoutThrowing) {
    mockProc->createFileAt("not_a_directory", "x");
    const std::filesystem::path filePath = std::filesystem::path(mockProc->getPath()) / "not_a_directory";
    const ProcessAnalyzer fileAnalyzer(filePath);

    std::vector<pid_t> pids;
    EXPECT_NO_THROW({
        for (const auto& info : fileAnalyzer.streamProcesses()) {
            pids.push_back(info.pid);
        }
    });
    EXPECT_TRUE(pids.empty());
}

// streamPids() documents that it yields PIDs in ascending order regardless of
// directory enumeration order. Collect the stream WITHOUT re-sorting so the
// assertion fails if listNumericDirectories() no longer sorts.
TEST_F(StreamTest, StreamPidsYieldsAscendingOrder) {
    auto pidStream = analyzer.streamPids();
    // SetUp() already built kPidA(10) and kPidB(20); add more in non-ascending
    // creation order so directory enumeration is unlikely to be ascending by luck.
    constexpr int kPidHigh = 35;
    constexpr int kPidLow = 5;
    constexpr int kPidMidHigh = 25;
    constexpr int kPidMidLow = 15;
    mockProc->buildProcess(kPidHigh).withName("p35").withParent(1).create();
    mockProc->buildProcess(kPidLow).withName("p05").withParent(1).create();
    mockProc->buildProcess(kPidMidHigh).withName("p25").withParent(1).create();
    mockProc->buildProcess(kPidMidLow).withName("p15").withParent(1).create();
    mockProc->createDirectoryAt("0");
    mockProc->createDirectoryAt("-1");

    std::vector<int> pids;
    for (int pid : pidStream) {
        pids.push_back(pid);
    }

    EXPECT_EQ(pids, (std::vector<int>{kPidLow, kPidA, kPidMidLow, kPidB, kPidMidHigh, kPidHigh}));
}

// A non-directory procPath must end streamPids() gracefully, mirroring the
// streamProcesses() guarantee, rather than throwing out of the coroutine.
TEST_F(StreamTest, StreamPidsOnNonDirectoryYieldsNothingWithoutThrowing) {
    mockProc->createFileAt("not_a_directory_pids", "x");
    const std::filesystem::path filePath = std::filesystem::path(mockProc->getPath()) / "not_a_directory_pids";
    const ProcessAnalyzer fileAnalyzer(filePath);

    std::vector<int> pids;
    EXPECT_NO_THROW({
        for (int pid : fileAnalyzer.streamPids()) {
            pids.push_back(pid);
        }
    });
    EXPECT_TRUE(pids.empty());
}

TEST_F(StreamTest, StreamsKeepTheirOwnAnalyzer) {
    ProcessAnalyzer changing(mockProc->getPath());
    auto pidStream = changing.streamPids();
    auto processStream = changing.streamProcesses();
    changing = ProcessAnalyzer(mockProc->getPath() + "/missing");

    std::vector<int> pids;
    for (int pid : pidStream) pids.push_back(pid);
    EXPECT_EQ(pids, (std::vector<int>{kPidA, kPidB}));
    pids.clear();
    for (const auto& info : processStream) pids.push_back(info.pid);
    EXPECT_EQ(pids, (std::vector<int>{kPidA, kPidB}));
}
