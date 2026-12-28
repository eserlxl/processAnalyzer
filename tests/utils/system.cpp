// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/system.h"
#include "utils/testing_framework.h"
#include "utils/types.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
constexpr const char* kTestVarName = "PROC_ANALYZER_TEST_VAR";
constexpr const char* kRoundTripVarName = "PROC_ANALYZER_ROUND_TRIP";
constexpr const char* kRoundTripValue = "hello_round_trip";
constexpr size_t largeStreamBytes = 200UZ * 1024UZ;
constexpr int signalExitBase = 128;

class ScopedEnvVar {
public:
    ScopedEnvVar(std::string name, const std::string& value) : name(std::move(name)) {
        if (const char* existing = std::getenv(this->name.c_str()); existing != nullptr) {
            previous = existing;
        }
        ::setenv(this->name.c_str(), value.c_str(), 1);
    }

    ~ScopedEnvVar() {
        if (previous.has_value()) {
            ::setenv(name.c_str(), previous->c_str(), 1);
        } else {
            ::unsetenv(name.c_str());
        }
    }

    ScopedEnvVar(const ScopedEnvVar&) = delete;
    ScopedEnvVar& operator=(const ScopedEnvVar&) = delete;
    ScopedEnvVar(ScopedEnvVar&&) = delete;
    ScopedEnvVar& operator=(ScopedEnvVar&&) = delete;

private:
    std::string name;
    std::optional<std::string> previous;
};
} // namespace

class ExecuteCommandTest : public TempDirTest {};

// ── getEnv ──────────────────────────────────────────────────────────────────

TEST(SystemUtilsTest, GetEnvRejectsEmptyName) {
    auto result = utils::getEnv("");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(SystemUtilsTest, GetEnvRejectsEqualsInName) {
    auto result = utils::getEnv("A=B");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(SystemUtilsTest, GetEnvRejectsNullByteInName) {
    const std::string nameWithNull{"AB\0C", 4};
    auto result = utils::getEnv(nameWithNull);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(SystemUtilsTest, GetEnvReturnsErrorForMissingVar) {
    ::unsetenv(kTestVarName);
    auto result = utils::getEnv(kTestVarName);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::envVarNotFound));
}

TEST(SystemUtilsTest, GetEnvReturnsValueForExistingVar) {
    ::setenv(kTestVarName, "test_value_42", 1);
    auto result = utils::getEnv(kTestVarName);
    ::unsetenv(kTestVarName);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), "test_value_42");
}

// ── setEnv / unsetEnv ────────────────────────────────────────────────────────

TEST(SystemUtilsTest, SetEnvAndGetEnvRoundTrip) {
    const ScopedEnvVar guard(kRoundTripVarName, "old value");
    auto setResult = utils::setEnv(kRoundTripVarName, kRoundTripValue);
    ASSERT_TRUE(setResult.has_value());
    auto getResult = utils::getEnv(kRoundTripVarName);
    ASSERT_TRUE(getResult.has_value());
    EXPECT_EQ(getResult.value(), kRoundTripValue);
}

TEST(SystemUtilsTest, UnsetEnvRemovesVar) {
    ::setenv(kRoundTripVarName, kRoundTripValue, 1);
    auto unsetResult = utils::unsetEnv(kRoundTripVarName);
    ASSERT_TRUE(unsetResult.has_value());
    auto getResult = utils::getEnv(kRoundTripVarName);
    EXPECT_FALSE(getResult.has_value());
}

TEST(SystemUtilsTest, SetEnvRejectsEmptyName) {
    auto result = utils::setEnv("", "value");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(SystemUtilsTest, SetEnvRejectsEqualsInName) {
    auto result = utils::setEnv("A=B", "value");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

// ── getCurrentWorkingDirectory ───────────────────────────────────────────────

TEST(SystemUtilsTest, GetCurrentWorkingDirectoryReturnsValidPath) {
    auto result = utils::getCurrentWorkingDirectory();
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().is_absolute());
    EXPECT_TRUE(std::filesystem::exists(result.value()));
}

TEST(SystemUtilsTest, SetCurrentWorkingDirectoryRejectsEmptyPath) {
    auto result = utils::setCurrentWorkingDirectory("");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

using EmbeddedNulTest = TempDirTest;

TEST_F(EmbeddedNulTest, RejectsChangingWorkingDirectory) {
    const auto original = fs::current_path();
    EXPECT_EQ(utils::setCurrentWorkingDirectory(testDir.native() + '\0' + "x"),
              std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument)));
    EXPECT_EQ(fs::current_path(), original);
    fs::current_path(original);
}

TEST(SystemUtilsTest, SetCurrentWorkingDirectoryChangesDir) {
    const auto originalCwd = fs::current_path();
    EXPECT_EQ(utils::getCurrentWorkingDirectory(), originalCwd);

    const MockProc temp("working_directory");
    const auto tempDir = fs::canonical(temp.getPath());
    auto setResult = utils::setCurrentWorkingDirectory(tempDir);
    ASSERT_TRUE(setResult.has_value());

    const auto newCwd = fs::current_path();
    EXPECT_EQ(newCwd, tempDir);
    EXPECT_EQ(utils::getCurrentWorkingDirectory(), newCwd);

    EXPECT_EQ(utils::setCurrentWorkingDirectory(tempDir / "missing"),
              std::unexpected(std::errc::no_such_file_or_directory));
    EXPECT_EQ(fs::current_path(), newCwd);

    // Restore original CWD.
    auto restoreResult = utils::setCurrentWorkingDirectory(originalCwd);
    EXPECT_TRUE(restoreResult.has_value());
}

// ── executeCommand ────────────────────────────────────────────────────────────

TEST(SystemUtilsTest, ExecuteCommandRejectsEmptyCommand) {
    auto result = utils::executeCommand("");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(SystemUtilsTest, ExecuteCommandCapturesStdout) {
    auto result = utils::executeCommand("echo hello");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_NE(result.value().stdoutStr.find("hello"), std::string::npos);
}

TEST(SystemUtilsTest, ExecuteCommandCapturesStderr) {
    auto result = utils::executeCommand("echo errline >&2");
    ASSERT_TRUE(result.has_value());
    EXPECT_NE(result.value().stderrStr.find("errline"), std::string::npos);
}

TEST_F(ExecuteCommandTest, TrailingSemicolonSucceeds) {
    auto result = utils::executeCommand("echo hello;");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_EQ(result.value().stdoutStr, "hello\n");
    EXPECT_TRUE(result.value().stderrStr.empty());
}

TEST_F(ExecuteCommandTest, TrailingCommentSucceeds) {
    auto result = utils::executeCommand("echo hello # note");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_EQ(result.value().stdoutStr, "hello\n");
    EXPECT_TRUE(result.value().stderrStr.empty());
}

TEST_F(ExecuteCommandTest, TmpdirWithSpacesDoesNotBreakCapture) {
    const std::filesystem::path spacedTmp = testDir / "dir with spaces";
    std::filesystem::create_directories(spacedTmp);
    const ScopedEnvVar tmpdirGuard("TMPDIR", spacedTmp.string());

    auto result = utils::executeCommand("echo hello");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_EQ(result.value().stdoutStr, "hello\n");
    EXPECT_TRUE(result.value().stderrStr.empty());
}

TEST_F(ExecuteCommandTest, MissingTmpdirDoesNotFailOrThrow) {
    const std::filesystem::path missingTmp = testDir / "missing_tmp_dir";
    const ScopedEnvVar tmpdirGuard("TMPDIR", missingTmp.string());

    auto result = utils::executeCommand("echo hello");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_EQ(result.value().stdoutStr, "hello\n");
    EXPECT_TRUE(result.value().stderrStr.empty());
}

TEST_F(ExecuteCommandTest, LargeOutputOnBothStreamsDoesNotHang) {
    const std::string cmd =
        "(head -c 204800 /dev/zero | tr '\\0' 'o') & "
        "(head -c 204800 /dev/zero | tr '\\0' 'e' >&2) & "
        "wait";
    auto result = utils::executeCommand(cmd);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_EQ(result.value().stdoutStr.size(), largeStreamBytes);
    EXPECT_EQ(result.value().stderrStr.size(), largeStreamBytes);
    EXPECT_TRUE(std::ranges::all_of(result.value().stdoutStr, [](char ch) { return ch == 'o'; }));
    EXPECT_TRUE(std::ranges::all_of(result.value().stderrStr, [](char ch) { return ch == 'e'; }));
}

TEST_F(ExecuteCommandTest, KilledBySignalReportsSignalExitCode) {
    auto result = utils::executeCommand("kill -TERM $$");
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, signalExitBase + SIGTERM);
}

TEST_F(ExecuteCommandTest, KeepsOutputWhenHandlerReapsShell) {
    std::array<int, 2> gate{};
    ASSERT_EXIT({
        // The background reader holds both output pipes open until the handler
        // reaps the shell and closes the write end of this pipe on descriptor 1.
        if (::prctl(PR_SET_CHILD_SUBREAPER, 1, 0, 0, 0) != 0) ::_exit(EXIT_FAILURE);
        ::close(STDIN_FILENO);
        ::close(STDOUT_FILENO);
        if (::pipe(gate.data()) != 0) ::_exit(EXIT_FAILURE);

        struct sigaction action {};
        action.sa_handler = [](int) {
            const int saved = errno;
            int status = 0;
            while (::waitpid(-1, &status, WNOHANG) > 0) ::close(STDOUT_FILENO);
            errno = saved;
        };
        ::sigemptyset(&action.sa_mask);
        // The program that starts the tests can block the signal.
        if (::sigaction(SIGCHLD, &action, nullptr) != 0 || ::sigprocmask(SIG_SETMASK, &action.sa_mask, nullptr) != 0) {
            ::_exit(EXIT_FAILURE);
        }

        const auto result = utils::executeCommand("echo out; echo err >&2; exec 3<&0; { read line <&3; echo late; } & sleep 0.1");
        ::waitpid(-1, nullptr, 0); // Collect the reader if the handler hasn't already.
        ::_exit(result && result->exitCode == -1 && result->stdoutStr == "out\nlate\n" && result->stderrStr == "err\n"
                    ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(ExecuteCommandTest, RejectsEmbeddedNul) {
    const std::string cmd{"echo hi\0echo bye", 16};
    auto result = utils::executeCommand(cmd);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}
