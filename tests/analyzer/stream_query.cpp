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
#include <generator>
#include <memory>
#include <string>
#include <sys/inotify.h>
#include <unistd.h>
#include <vector>

using namespace process_analyzer;

class StreamQueryProcessesTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_streamquery_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kPidAlpha = 100;
    static constexpr int kPidBravo = 200;
    static constexpr int kPidCharlie = 300;

    void SetUp() override {
        mockProc->buildProcess(kPidAlpha).withName("alpha_proc").withParent(1).create();
        mockProc->buildProcess(kPidBravo).withName("bravo_unique").withParent(1).create();
        mockProc->buildProcess(kPidCharlie).withName("charlie_proc").withParent(1).create();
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
    const auto otherStat = analyzer.getProcPath() / std::to_string(kPidAlpha) / "stat";
    ProcessFilter filter;
    filter.pidFilter = kPidBravo;
    bool leftAlone = false;
    // A program that searches the temporary folder reads this one as well.
    for (int attempts = 5; !leftAlone && attempts > 0; --attempts) {
        const utils::ScopedFd events(::inotify_init1(IN_CLOEXEC | IN_NONBLOCK));
        if (events.get() < 0) GTEST_SKIP() << "No inotify instance is free";
        ASSERT_GE(::inotify_add_watch(events.get(), otherStat.c_str(), IN_OPEN), 0);
        ASSERT_GE(::inotify_add_watch(events.get(), analyzer.getProcPath().c_str(), IN_ACCESS), 0);

        std::vector<pid_t> pids;
        for (const auto& info : analyzer.streamQueryProcesses(filter)) {
            pids.push_back(info.pid);
        }
        EXPECT_EQ(pids, std::vector<pid_t>{kPidBravo});

        inotify_event event{};
        leftAlone = ::read(events.get(), &event, sizeof(event)) == -1 && errno == EAGAIN;
    }
    EXPECT_TRUE(leftAlone) << "The list of processes or another process was read";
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

TEST_F(StoredStreamTest, KeepsItsOwnAnalyzer) {
    ProcessFilter nameFilter;
    nameFilter.nameContains = "proc";
    ProcessFilter pidFilter;
    pidFilter.pidFilter = kPidBravo;

    ProcessAnalyzer changing(mockProc->getPath());
    auto lazyStream = changing.streamQueryProcesses(nameFilter);
    auto sortedStream = changing.streamQueryProcesses(nameFilter, ProcessSortField::pid, SortOrder::desc);
    auto singlePidStream = changing.streamQueryProcesses(pidFilter);
    changing = ProcessAnalyzer(mockProc->getPath() + "/missing");

    const auto collect = [](std::generator<ProcessInfo>& stream) {
        std::vector<int> pids;
        for (const auto& info : stream) pids.push_back(info.pid);
        return pids;
    };
    EXPECT_EQ(collect(lazyStream), (std::vector<int>{kPidAlpha, kPidCharlie}));
    EXPECT_EQ(collect(sortedStream), (std::vector<int>{kPidCharlie, kPidAlpha}));
    EXPECT_EQ(collect(singlePidStream), std::vector<int>{kPidBravo});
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
