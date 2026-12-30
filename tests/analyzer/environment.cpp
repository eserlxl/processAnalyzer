// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h" // For MockProc

#include <csignal>
#include <filesystem>
#include <memory>
#include <string>
#include <sys/inotify.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

using namespace process_analyzer;

class GetProcessEnvironmentTest : public ::testing::Test {
protected:
    std::unique_ptr<MockProc> mockProc{std::make_unique<MockProc>("mock_proc_environ_test")};
    ProcessAnalyzer analyzer{mockProc->getPath()};

    static constexpr int kPid = 6000;
    static constexpr int kAbsentPid = 9999;

    void SetUp() override {
        using namespace std::string_literals;
        mockProc->buildProcess(kPid).withName("envproc").withParent(1).create();
        mockProc->createProcFile(kPid, "environ", "Z=first\0PS1=user$ \0Z=third\0Z=third\0DISPLAY=\0"s);
    }
};

TEST_F(GetProcessEnvironmentTest, ReturnsEnvironmentEntries) {
    auto result = analyzer.getProcessEnvironment(kPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(*result, (std::vector<std::string>{"Z=first", "PS1=user$ ", "Z=third", "Z=third", "DISPLAY="}));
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

    ProcessAnalyzer realProc("/proc");
    const auto result = realProc.getProcessEnvironment(child.pid());
    ASSERT_TRUE(result.has_value()) << result.error().message();
    EXPECT_TRUE(result->empty());

    ParsedArguments args;
    args.command = "show";
    args.pid = child.pid();
    args.showEnv = true;
    EXPECT_EQ(runCommand(args, realProc), 0);
}

TEST_F(GetProcessEnvironmentTest, UnreadableEnvironReturnsPermissionDenied) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    const auto environPath = std::filesystem::path(mockProc->getPath()) / std::to_string(kPid) / "environ";
    std::filesystem::permissions(environPath, std::filesystem::perms::none, std::filesystem::perm_options::replace);

    const utils::ScopedFd notifications(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    const int watch = ::inotify_add_watch(notifications.get(), (environPath.parent_path() / "status").c_str(), IN_OPEN);
    auto result = analyzer.getProcessEnvironment(kPid);
    // Older kernels lock this file of a zombie, which has no environment any more.
    mockProc->createStat(kPid, {.pid = kPid, .comm = "zombie", .state = 'Z'});
    const auto zombie = analyzer.getProcessEnvironment(kPid);

    std::filesystem::permissions(environPath,
                                 std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                 std::filesystem::perm_options::replace);

    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
    EXPECT_EQ(zombie, std::vector<std::string>{});
    // The stat file alone tells that it is a zombie.
    EXPECT_GE(watch, 0);
    inotify_event event{};
    EXPECT_EQ(::read(notifications.get(), &event, sizeof(event)), -1);
}

TEST(GetProcessEnvironmentEdgeCases, EntryWithEqualsInValuePreserved) {
    constexpr int kPid = 6100;
    MockProc mockProc("mock_proc_environ_equals_test");
    ProcessAnalyzer analyzer(mockProc.getPath());
    mockProc.buildProcess(kPid).withName("proc").withParent(1).create();

    constexpr size_t valueSize = size_t{64} * 1024;
    const std::string value(valueSize, 'x');
    mockProc.createEnviron(kPid, {{"A", value}, {"B", value}, {"LS_COLORS", "di=34:ln=36"}});

    auto result = analyzer.getProcessEnvironment(kPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 3U);
    EXPECT_EQ(result->back(), "LS_COLORS=di=34:ln=36");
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
