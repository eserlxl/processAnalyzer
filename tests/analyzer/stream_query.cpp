// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"

#include <algorithm>
#include <cerrno>
#include <filesystem>
#include <memory>
#include <string>
#include <sys/inotify.h>
#include <unistd.h>
#include <vector>

class StreamQueryProcessesTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    static constexpr int kPidAlpha = 100;
    static constexpr int kPidBravo = 200;
    static constexpr int kPidCharlie = 300;

    StreamQueryProcessesTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_streamquery_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
        mockProc->buildProcess(kPidAlpha).withName("alpha_proc").withParent(1).create();
        mockProc->buildProcess(kPidBravo).withName("bravo_unique").withParent(1).create();
        mockProc->buildProcess(kPidCharlie).withName("charlie_proc").withParent(1).create();
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(StreamQueryProcessesTest, FilterOnlyReturnsMatchingProcesses) {
    ProcessFilter filter;
    filter.nameContains = "bravo";

    std::vector<std::string> names;
    for (const auto& info : analyzer.streamQueryProcesses(filter)) {
        names.push_back(info.name);
    }
    ASSERT_EQ(names.size(), 1U);
    EXPECT_EQ(names[0], "bravo_unique");
}

TEST_F(StreamQueryProcessesTest, PidLookupLeavesOtherProcessesAlone) {
    const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
    if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    const auto otherStat = analyzer.getProcPath() / std::to_string(kPidAlpha) / "stat";
    ASSERT_GE(::inotify_add_watch(events.get(), otherStat.c_str(), IN_OPEN), 0);
    ASSERT_GE(::inotify_add_watch(events.get(), analyzer.getProcPath().c_str(), IN_ACCESS), 0);

    ProcessFilter filter;
    filter.pidFilter = kPidBravo;
    std::vector<pid_t> pids;
    for (const auto& info : analyzer.streamQueryProcesses(filter)) {
        pids.push_back(info.pid);
    }
    EXPECT_EQ(pids, std::vector<pid_t>{kPidBravo});

    inotify_event event{};
    const auto bytesRead = ::read(events.get(), &event, sizeof(event));
    const int readError = errno;
    ASSERT_EQ(bytesRead, -1) << "The list of processes or another process was read";
    EXPECT_EQ(readError, EAGAIN);
}

class StoredStreamTest : public StreamQueryProcessesTest {};

TEST_F(StoredStreamTest, IteratesAfterTemporaryFilterIsDestroyed) {
    auto stream = analyzer.streamQueryProcesses([] {
        ProcessFilter filter;
        filter.nameContains = "bravo";
        return filter;
    }());

    std::vector<int> pids;
    for (const auto& info : stream) {
        pids.push_back(info.pid);
    }
    EXPECT_EQ(pids, std::vector<int>{kPidBravo});
}

TEST_F(StoredStreamTest, IteratesAfterDefaultFilterIsDestroyed) {
    auto stream = analyzer.streamQueryProcesses();

    std::vector<int> pids;
    for (const auto& info : stream) {
        pids.push_back(info.pid);
    }
    EXPECT_EQ(pids, (std::vector<int>{kPidAlpha, kPidBravo, kPidCharlie}));
}

TEST_F(StoredStreamTest, RetainsFilterValuesFromStreamCreation) {
    ProcessFilter filter;
    filter.nameContains = "bravo";
    auto stream = analyzer.streamQueryProcesses(filter);
    filter.nameContains = "alpha";

    std::vector<int> pids;
    for (const auto& info : stream) {
        pids.push_back(info.pid);
    }
    EXPECT_EQ(pids, std::vector<int>{kPidBravo});
}

TEST_F(StreamQueryProcessesTest, NoFilterReturnsAllProcesses) {
    std::vector<int> pids;
    for (const auto& info : analyzer.streamQueryProcesses()) {
        pids.push_back(info.pid);
    }
    std::ranges::sort(pids);
    EXPECT_EQ(pids, (std::vector<int>{kPidAlpha, kPidBravo, kPidCharlie}));
}

TEST_F(StreamQueryProcessesTest, DefaultSortIsAscendingByPid) {
    std::vector<int> pids;
    for (const auto& info : analyzer.streamQueryProcesses()) {
        pids.push_back(info.pid);
    }
    ASSERT_EQ(pids.size(), 3U);
    EXPECT_TRUE(std::ranges::is_sorted(pids));
}

TEST_F(StreamQueryProcessesTest, StreamsPidsInTheRequestedOrder) {
    mockProc->buildProcess(1).withName("init").create();
    const auto pids = [&](ProcessSortField field, SortOrder order) {
        std::vector<int> out;
        for (const auto& info : analyzer.streamQueryProcesses({}, field, order)) out.push_back(info.pid);
        return out;
    };
    EXPECT_EQ(pids(ProcessSortField::name, SortOrder::asc), (std::vector<int>{kPidAlpha, kPidBravo, kPidCharlie, 1}));
    EXPECT_EQ(pids(ProcessSortField::name, SortOrder::desc), (std::vector<int>{1, kPidCharlie, kPidBravo, kPidAlpha}));
    EXPECT_EQ(pids(ProcessSortField::pid, SortOrder::desc), (std::vector<int>{kPidCharlie, kPidBravo, kPidAlpha, 1}));
}

TEST_F(StreamQueryProcessesTest, FilterWithSortReturnsOnlyMatching) {
    ProcessFilter filter;
    filter.nameContains = "proc";

    std::vector<std::string> names;
    for (const auto& info : analyzer.streamQueryProcesses(
             filter, ProcessSortField::name, SortOrder::asc)) {
        names.push_back(info.name);
    }
    ASSERT_EQ(names.size(), 2U);
    EXPECT_EQ(names[0], "alpha_proc");
    EXPECT_EQ(names[1], "charlie_proc");
}
