// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"
#include "utils/testing_framework.h" // For MockProc

#include <algorithm>
#include <csignal>
#include <filesystem>
#include <memory>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

class GetProcessEnvironmentTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    static constexpr int kPid = 6000;
    static constexpr int kAbsentPid = 9999;

    GetProcessEnvironmentTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_environ_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
        mockProc->buildProcess(kPid).withName("envproc").withParent(1)
            .withEnviron({{"HOME", "/root"}, {"PATH", "/usr/bin"}}).create();
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetProcessEnvironmentTest, ReturnsEnvironmentEntries) {
    auto result = analyzer.getProcessEnvironment(kPid);
    ASSERT_TRUE(result.has_value());
    const auto& env = result.value();

    EXPECT_NE(std::ranges::find(env, "HOME=/root"), env.end());
    EXPECT_NE(std::ranges::find(env, "PATH=/usr/bin"), env.end());
    EXPECT_EQ(env.size(), 2U);
}

TEST_F(GetProcessEnvironmentTest, AbsentPidReturnsError) {
    auto result = analyzer.getProcessEnvironment(kAbsentPid);
    EXPECT_FALSE(result.has_value());
}

TEST_F(GetProcessEnvironmentTest, ZombieHasAnEmptyEnvironment) {
    const ChildProcess child;
    ASSERT_EQ(::kill(child.pid(), SIGKILL), 0);
    siginfo_t info{};
    ASSERT_EQ(::waitid(P_PID, static_cast<id_t>(child.pid()), &info, WEXITED | WNOWAIT), 0);

    analyzer.setProcPath(originalProcPath);
    const auto result = analyzer.getProcessEnvironment(child.pid());
    ASSERT_TRUE(result.has_value()) << result.error().message();
    EXPECT_TRUE(result->empty());

    ParsedArguments args;
    args.command = "show";
    args.pid = child.pid();
    args.showEnv = true;
    EXPECT_EQ(runCommand(args, analyzer), 0);
}

TEST_F(GetProcessEnvironmentTest, UnreadableEnvironReturnsPermissionDenied) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    const auto environPath = std::filesystem::path(mockProc->getPath()) / std::to_string(kPid) / "environ";
    std::filesystem::permissions(environPath, std::filesystem::perms::none, std::filesystem::perm_options::replace);

    auto result = analyzer.getProcessEnvironment(kPid);

    std::filesystem::permissions(environPath,
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

TEST(GetProcessEnvironmentEdgeCases, EntryWithEqualsInValuePreserved) {
    constexpr int kPid = 6100;
    MockProc mockProc("mock_proc_environ_equals_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("proc").withParent(1).create();

    // Environ file with a value that contains '=': PATH=/usr/bin:/bin
    std::string content = "PATH=/usr/bin:/bin";
    content += '\0';
    mockProc.createFileAt(std::to_string(kPid) + "/environ", content);

    auto result = analyzer.getProcessEnvironment(kPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front(), "PATH=/usr/bin:/bin");
}

TEST(GetProcessEnvironmentEdgeCases, EmptyEnvironReturnsEmptyVector) {
    constexpr int kPid = 6200;
    MockProc mockProc("mock_proc_environ_empty_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("proc").withParent(1).create();
    mockProc.createFileAt(std::to_string(kPid) + "/environ", "");

    auto result = analyzer.getProcessEnvironment(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}
