// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <algorithm>
#include <filesystem>
#include <unistd.h>
#include <vector>

namespace {
constexpr int kPidA = 101;
constexpr int kPidB = 202;
constexpr int kPidC = 303;
} // namespace

TEST(PidsTest, ReturnsPidListFromMockProc) {
    MockProc mockProc("mock_proc_pids_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kPidA).withName("alpha").withParent(1).create();
    mockProc.buildProcess(kPidB).withName("beta").withParent(1).create();
    mockProc.buildProcess(kPidC).withName("gamma").withParent(1).create();

    auto result = analyzer.getPids();
    ASSERT_TRUE(result.has_value());

    auto pids = result.value();
    std::ranges::sort(pids);
    EXPECT_EQ(pids, (std::vector<int>{kPidA, kPidB, kPidC}));
}

TEST(PidsTest, ReturnsFileNotFoundWhenProcPathAbsent) {
    MockProc mockProc("mock_proc_missing_root");
    ProcessAnalyzer analyzer(std::filesystem::path(mockProc.getPath()) / "missing");

    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::fileNotFound));
}

TEST(PidsTest, ReturnsSystemErrorWhenProcPathIsNotDirectory) {
    MockProc mockProc("mock_proc_pids_not_a_dir");
    mockProc.createFileAt("not_a_dir", "x");
    const std::filesystem::path filePath =
        std::filesystem::path(mockProc.getPath()) / "not_a_dir";
    ProcessAnalyzer analyzer(filePath);

    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerSystemError));
}

TEST(PidsTest, ListsPositivePidDirectoriesInAscendingOrder) {
    MockProc mockProc("mock_proc_numeric_pids");
    mockProc.createDirectoryAt("202");
    mockProc.createDirectoryAt("101");
    mockProc.createDirectoryAt("0");
    mockProc.createDirectoryAt("-1");
    mockProc.createDirectoryAt("123abc");
    mockProc.createDirectoryAt("999999999999999999999");
    mockProc.createFileAt("303", "x");
    mockProc.createSymlinkAt("404", "missing");
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getPids();
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (std::vector<int>{kPidA, kPidB}));
}

TEST(LockedProcTest, ProcRootUnderLockedParentReturnsPermissionDenied) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    MockProc mockProc("mock_proc_locked_root");
    const auto parent = std::filesystem::path(mockProc.getPath()) / "locked";
    mockProc.createDirectoryAt("locked/proc");
    std::filesystem::permissions(parent, std::filesystem::perms::none);
    ProcessAnalyzer analyzer(parent / "proc");

    const auto denied = utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    auto result = analyzer.getPids();
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), denied);

    auto details = analyzer.getProcessDetails(kPidA);
    ASSERT_FALSE(details.has_value());
    EXPECT_EQ(details.error(), denied);

    auto stream = analyzer.streamPids();
    EXPECT_TRUE(stream.begin() == stream.end());
}
