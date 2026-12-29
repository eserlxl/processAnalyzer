// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/args.h" // Includes analyzer/process_model.h indirectly
#include "cli/output.h"
#include "utils/string.h"

#include <vector>
#include <string>
#include <string_view>
#include <initializer_list>
#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <optional>
#include <ranges>
#include <regex>
#include <span>
#include <csignal>
#include <iostream>
#include <sstream>
#include <utility>

using namespace process_analyzer;

// Define a test fixture to manage argument buffers and ensure thread-safety.
class ArgsTestFixture : public ::testing::Test {
protected:
    // PID values
    constexpr static int testPid = 1234;
    constexpr static int testPpid = 5678;
    constexpr static int testPidReject = 42;
    constexpr static int testPpidReject = 1;
    constexpr static const char* maxLlStr = "9223372036854775807";
    constexpr static const char* minLlStr = "-9223372036854775807";

    // Name values
    constexpr static const char* testNameFirefox = "firefox";
    constexpr static const char* testNameChrome = "chrome";

    // User values
    constexpr static const char* testUserRoot = "root";
    constexpr static const char* testUserUser1 = "user1";

    // Output formats
    constexpr static const char* testOutputJson = "json";
    constexpr static const char* testOutputVertical = "vertical";
    constexpr static const char* testOutputCsv = "csv";

    // State filter
    constexpr static char testStateR = 'R';
    constexpr static char testStateS = 'S';

    // Dummy path used to test that --config-file is rejected as an unknown option.
    constexpr static const char* testConfigFileDefault = "/etc/processAnalyzer.conf";

    // Other filter values
    constexpr static int testPpidMultipleOptions = 1000;
    constexpr static int testPidGeneric = 123;


    // Helper to convert std::vector<std::string> to std::vector<char*> for argv.
    // Creates mutable copies of the strings to avoid potential undefined behavior
    // if parseCommandLine were to modify the contents of argv.
    // This method uses the fixture's member 'argBuffers_' for thread-safe storage.
    std::vector<char*> makeArgv(const std::vector<std::string>& args) {
        argBuffers.clear(); // Clear previous arguments to reuse the buffer
        argBuffers.reserve(args.size());

        for (const std::string& arg : args) {
            argBuffers.emplace_back(arg.begin(), arg.end());
            argBuffers.back().push_back('\0'); // Null-terminate the string
        }

        std::vector<char*> argv;
        argv.reserve(argBuffers.size());
        for (auto& buffer : argBuffers) {
            argv.push_back(buffer.data()); // Get pointer to the managed buffer
        }
        return argv; // Return pointers to the managed data
    }

    // Use TEST_F macro in tests below, which will automatically call SetUp()
    // and TearDown() for each test.
    void SetUp() override {
        // Initialization for each test if needed.
        // For now, makeArgv clears argBuffers_ at the start of each call,
        // so explicit clearing here is not strictly necessary but good practice.
        argBuffers.clear();
    }

    void TearDown() override {
        // Cleanup for each test if needed.
        argBuffers.clear(); // Ensure buffer is clean after test
    }

private:
    // Buffer storage for argument strings. This is a member of the fixture,
    // making it thread-safe when tests are run in parallel, as each test
    // instance will have its own 'argBuffers_'.
    std::vector<std::vector<char>> argBuffers;
};

// Use TEST_F macro for all tests to associate them with the fixture.
TEST_F(ArgsTestFixture, ParseCommandLineBasic) {
    std::vector<std::string> args = {"processAnalyzer", "list"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        EXPECT_FALSE(parsedArgs.value().pid.has_value());
        EXPECT_FALSE(parsedArgs.value().name.has_value());
        EXPECT_FALSE(parsedArgs.value().user.has_value());
        EXPECT_FALSE(parsedArgs.value().briefMode);
        EXPECT_EQ(parsedArgs.value().sortOrder, SortOrder::asc);
        EXPECT_TRUE(parsedArgs.value().selectedColumns.empty());
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithPid) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPid)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        ASSERT_TRUE(parsedArgs.value().pid.has_value());
        EXPECT_EQ(parsedArgs.value().pid.value(), testPid);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithPidShort) {
    std::vector<std::string> args = {"processAnalyzer", "show", "-p", std::to_string(testPid)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        ASSERT_TRUE(parsedArgs.value().pid.has_value());
        EXPECT_EQ(parsedArgs.value().pid.value(), testPid);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithName) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--name", testNameFirefox};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().name.has_value());
        EXPECT_EQ(parsedArgs.value().name.value(), testNameFirefox);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithUser) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--user", testUserRoot};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().user.has_value());
        EXPECT_EQ(parsedArgs.value().user.value(), testUserRoot);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithBrief) {
    for (const std::string option : {"--brief", "-b"}) {
        std::vector<std::string> args = {"processAnalyzer", "list", option};
        std::vector<char*> argv = makeArgv(args);
        const auto parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);
        ASSERT_TRUE(parsedArgs.has_value()) << option;
        EXPECT_EQ(parsedArgs->command, "list");
        EXPECT_TRUE(parsedArgs->briefMode) << option;
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithColumns) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--columns", "pid,name"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_EQ(parsedArgs.value().selectedColumns.size(), 2);
        EXPECT_EQ(parsedArgs.value().selectedColumns[0], "pid");
        EXPECT_EQ(parsedArgs.value().selectedColumns[1], "name");
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithNoTruncateCmdline) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--no-truncate-cmdline"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        EXPECT_TRUE(parsedArgs.value().noTruncateCmdline);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithOutput) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--output", testOutputJson};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().outputFormat.has_value());
        EXPECT_EQ(parsedArgs.value().outputFormat.value(), testOutputJson);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithVerticalOutput) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPid), "--output", testOutputVertical};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        ASSERT_TRUE(parsedArgs.value().outputFormat.has_value());
        EXPECT_EQ(parsedArgs.value().outputFormat.value(), testOutputVertical);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithStateFilter) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--state", std::string(1, testStateR)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().stateFilter.has_value());
        EXPECT_EQ(parsedArgs.value().stateFilter.value(), testStateR);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithSortByAscending) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--sort-by", "pid", "--sort-order", "asc"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().sortBy.has_value());
        EXPECT_EQ(parsedArgs.value().sortBy.value(), ProcessSortField::pid);
        EXPECT_EQ(parsedArgs.value().sortOrder, SortOrder::asc);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithSortByDescending) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--sort-by", "name", "--sort-order", "desc"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().sortBy.has_value());
        EXPECT_EQ(parsedArgs.value().sortBy.value(), ProcessSortField::name);
        EXPECT_EQ(parsedArgs.value().sortOrder, SortOrder::desc);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithHelp) {
    std::vector<std::string> args = {"processAnalyzer", "--help"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_TRUE(parsedArgs.value().showHelp);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithChildren) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPidGeneric), "--children"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        EXPECT_TRUE(parsedArgs.value().showChildren);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithOpenFiles) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPidGeneric), "--open-files"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        EXPECT_TRUE(parsedArgs.value().showOpenFiles);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseSystemWatchWithInterval) {
    constexpr int kInterval = 5;
    std::vector<std::string> args = {"processAnalyzer", "system", "--watch", std::to_string(kInterval)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs.value().command, "system");
    ASSERT_TRUE(parsedArgs.value().watchIntervalSeconds.has_value());
    EXPECT_EQ(parsedArgs.value().watchIntervalSeconds.value(), kInterval);
}

TEST_F(ArgsTestFixture, ParseSystemWatchDefaultsInterval) {
    std::vector<std::string> args = {"processAnalyzer", "system", "--watch"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs.value().watchIntervalSeconds, 2);
}

TEST_F(ArgsTestFixture, ParseWatchRejectedOutsideSystem) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--watch"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseTopWithCount) {
    constexpr int kCount = 5;
    std::vector<std::string> args = {"processAnalyzer", "top", "--count", std::to_string(kCount)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs.value().command, "top");
    ASSERT_TRUE(parsedArgs.value().topCount.has_value());
    EXPECT_EQ(parsedArgs.value().topCount.value(), kCount);
    EXPECT_FALSE(parsedArgs.value().topByIo);
}

TEST_F(ArgsTestFixture, ParseTopByIo) {
    std::vector<std::string> args = {"processAnalyzer", "top", "--io"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_TRUE(parsedArgs.value().topByIo);
}

TEST_F(ArgsTestFixture, ParseTopOptionsRejectedOutsideTop) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--io"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseTopByMem) {
    std::vector<std::string> args = {"processAnalyzer", "top", "--mem"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_TRUE(parsedArgs.value().topByMem);
    EXPECT_FALSE(parsedArgs.value().topByIo);
}

TEST_F(ArgsTestFixture, ParseTopIoAndMemMutuallyExclusive) {
    std::vector<std::string> args = {"processAnalyzer", "top", "--io", "--mem"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseTopWatchAccepted) {
    constexpr int kInterval = 2;
    std::vector<std::string> args = {"processAnalyzer", "top", "--watch", std::to_string(kInterval)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs.value().command, "top");
    ASSERT_TRUE(parsedArgs.value().watchIntervalSeconds.has_value());
    EXPECT_EQ(parsedArgs.value().watchIntervalSeconds.value(), kInterval);
}

TEST_F(ArgsTestFixture, ParseCommandLineWithThreads) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPidGeneric), "--threads"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        EXPECT_TRUE(parsedArgs.value().showThreads);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithNetwork) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", std::to_string(testPidGeneric), "--network"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "show");
        EXPECT_TRUE(parsedArgs.value().showNetworkConnections);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, NetworkPortFilterForList) {
    auto argv = makeArgv({"processAnalyzer", "list", "--local-port", "8080"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkLocalPort.has_value());
    EXPECT_EQ(*parsed->networkLocalPort, static_cast<uint16_t>(8080));
    EXPECT_FALSE(parsed->showNetworkConnections);
}

TEST_F(ArgsTestFixture, NetworkPortFilterRejectedForShowCommand) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"processAnalyzer", "show", "--pid", "1", "--local-port", "8080"},
             {"processAnalyzer", "show", "--pid", "1", "--network", "8080"},
         })) {
        auto argv = makeArgv(args);
        EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineWithPpidFilter) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--ppid", std::to_string(testPpid)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().ppidFilter.has_value());
        EXPECT_EQ(parsedArgs.value().ppidFilter.value(), testPpid);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineRejectsConfigFile) {
    // --config-file was removed (it was parsed but silently ignored); now an unknown option.
    std::vector<std::string> args = {"processAnalyzer", "list", "--config-file", testConfigFileDefault};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_FALSE(parsedArgs.has_value());
}

class PidOptionTest : public ArgsTestFixture {};

TEST_F(PidOptionTest, RejectsPidOptionAfterPositionalPid) {
    auto argv = makeArgv({"processAnalyzer", "pid", "1234", "--pid", "5678"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
}

TEST_F(PidOptionTest, RejectsPidOptionForControlCommands) {
    for (const char* command : {"signal", "renice", "affinity"}) {
        for (const char* option : {"--pid", "-p"}) {
            SCOPED_TRACE(std::string(command) + " " + option);
            auto argv = makeArgv({"processAnalyzer", command, "1234", "0", option, "5678"});
            EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
        }
    }
}

TEST_F(PidOptionTest, RejectsPidOptionForSystem) {
    auto argv = makeArgv({"processAnalyzer", "system", "--pid", "1234"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
}

TEST_F(PidOptionTest, RejectsNonPositivePids) {
    for (const char* pid : {"0", "-1"}) {
        SCOPED_TRACE(pid);
        for (const auto& args : std::vector<std::vector<std::string>>{
                 {"processAnalyzer", "show", "--pid", pid},
                 {"processAnalyzer", "list", "-p", pid},
                 {"processAnalyzer", "pid", pid},
                 {"processAnalyzer", "signal", pid, "0"},
                 {"processAnalyzer", "renice", pid, "5"},
                 {"processAnalyzer", "affinity", pid, "0"},
             }) {
            SCOPED_TRACE(args[1]);
            auto argv = makeArgv(args);
            EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
        }
    }
}

class OptionScopeTest : public ArgsTestFixture {
protected:
    static constexpr auto connectionFilters = std::to_array<std::pair<const char*, const char*>>({
        {"--local-port", "8080"}, {"--remote-port", "443"}, {"--remote-addr", "10.0.0.1"},
        {"--remote-addr-regex", R"(^10\.)"}, {"--net-protocol", "tcp"}, {"--net-state", "listen"},
    });

    void expectParse(std::vector<std::string> args,
                     std::initializer_list<std::string_view> diagnostics = {}) {
        SCOPED_TRACE(testing::PrintToString(args));
        args.insert(args.begin(), "processAnalyzer");
        const auto argv = makeArgv(args);
        testing::internal::CaptureStderr();
        const auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
        const std::string error = testing::internal::GetCapturedStderr();
        EXPECT_EQ(parsed.has_value(), diagnostics.size() == 0) << error;
        if (diagnostics.size() == 0) {
            EXPECT_TRUE(error.empty()) << error;
        } else {
            EXPECT_TRUE(error.starts_with("Error: ")) << error;
            for (const auto diagnostic : diagnostics) {
                EXPECT_TRUE(error.contains(diagnostic)) << error;
            }
        }
    }
};

TEST_F(OptionScopeTest, ChecksCommandOptions) {
    struct Case {
        std::vector<std::string> args;
        std::string_view refusedOption;
    };
    const auto cases = std::to_array<Case>({
        {.args = {"summary", "--sort-by", "pid"}, .refusedOption = "--sort-by cannot be used with the 'summary' command."},
        {.args = {"summary", "--network"}, .refusedOption = "--network"},
        {.args = {"summary", "--output", "csv"}, .refusedOption = "--output csv"},
        {.args = {"summary", "--columns", "pid"}, .refusedOption = "--columns"},
        {.args = {"summary", "--no-truncate-cmdline"}, .refusedOption = "--no-truncate-cmdline"},
        {.args = {"system", "--field", "pid"}, .refusedOption = "--field"},
        {.args = {"system", "--columns", "pid"}, .refusedOption = "--columns"},
        {.args = {"system", "--no-truncate-cmdline"}, .refusedOption = "--no-truncate-cmdline"},
        {.args = {"system", "-o", "vertical"}, .refusedOption = "-o vertical"},
        {.args = {"top", "--sort-by", "pid"}, .refusedOption = "--sort-by"},
        {.args = {"top", "--sort-order", "desc"}, .refusedOption = "--sort-order"},
        {.args = {"top", "--field", "pid"}, .refusedOption = "--field"},
        {.args = {"top", "--network"}, .refusedOption = "--network"},
        {.args = {"show", "--pid", "1", "--name", "other"}, .refusedOption = "--name"},
        {.args = {"show", "--pid", "1", "--local-port", "8080"}, .refusedOption = "--local-port"},
        {.args = {"pid", "1", "--ppid", "2"}, .refusedOption = "--ppid"},
        {.args = {"list", "--watch"}, .refusedOption = "--watch"},
        {.args = {"name", "worker", "--io"}, .refusedOption = "--io"},
        {.args = {"user", "root", "--threads"}, .refusedOption = "--threads"},
        {.args = {"signal", "1", "0", "--output", "json"}, .refusedOption = "--output"},
        {.args = {"renice", "1", "5", "-u", "root"}, .refusedOption = "-u"},
        {.args = {"affinity", "1", "0", "-b"}, .refusedOption = "-b"},
        {.args = {"list", "--local-port", "8080", "--sort-by", "pid"}, .refusedOption = {}},
        {.args = {"name", "worker", "--remote-port", "443", "--field", "pid"}, .refusedOption = {}},
        {.args = {"user", "root", "--net-protocol", "tcp", "-s", "S"}, .refusedOption = {}},
        {.args = {"show", "--pid", "1", "--network"}, .refusedOption = {}},
        {.args = {"pid", "1", "--columns", "pid"}, .refusedOption = {}},
        {.args = {"top", "-p", "1", "--ppid", "2", "--cmdline=--watch", "--count", "5", "--mem", "-o", "json"}, .refusedOption = {}},
        {.args = {"top", "--columns", "user,cmdline", "--no-truncate-cmdline", "--watch"}, .refusedOption = {}},
        {.args = {"top", "--columns", "user,cmdline", "-o", "json"}, .refusedOption = {}},
        {.args = {"system", "--output", "json"}, .refusedOption = {}},
        {.args = {"summary", "--output", "json"}, .refusedOption = {}},
        {.args = {"summary", "-p", "1", "--name", "a", "-u", "root", "--state", "S", "--max-vm", "5"}, .refusedOption = {}},
        {.args = {"summary", "--pid", "1", "--user", "root"}, .refusedOption = {}},
        {.args = {"signal", "--help"}, .refusedOption = {}},
        {.args = {"renice", "1", "5", "-h"}, .refusedOption = {}},
        {.args = {"affinity", "--help"}, .refusedOption = {}},
    });

    for (const auto& [args, refusedOption] : cases) {
        if (refusedOption.empty()) {
            expectParse(args);
        } else {
            expectParse(args, {refusedOption, "'" + args.front() + "' command"});
        }
    }
    for (const auto& [option, value] : connectionFilters) {
        expectParse({"top", option, value}, {option, "'top' command"});
        expectParse({"summary", option, value}, {option, "'summary' command"});
    }
}

TEST_F(OptionScopeTest, RejectsFiltersThatReplaceOperands) {
    struct Case {
        std::vector<std::string> args;
        std::string_view filter;
    };
    for (const auto& [args, filter] : std::to_array<Case>({
             {.args = {"pid", "1", "--pid", "2"}, .filter = "--pid"},
             {.args = {"pid", "1", "-p", "2"}, .filter = "--pid"},
             {.args = {"name", "worker", "--name", "other"}, .filter = "--name"},
             {.args = {"user", "worker", "--user", "other"}, .filter = "--user"},
             {.args = {"user", "worker", "-u", "other"}, .filter = "--user"},
         })) {
        expectParse(args, {std::string(filter) + " was given more than once."});
    }
}

TEST_F(OptionScopeTest, RefusesRepeatedFiltersAndKeepsLastNonFilter) {
    struct FilterCase {
        std::string first;
        std::string second;
        std::string value;
        std::string canonical;
    };
    const auto cases = std::to_array<FilterCase>({
        {.first = "--pid", .second = "--pid", .value = "1", .canonical = "--pid"},
        {.first = "-p", .second = "-p", .value = "1", .canonical = "--pid"},
        {.first = "--pid", .second = "-p", .value = "1", .canonical = "--pid"},
        {.first = "-p", .second = "--pid", .value = "1", .canonical = "--pid"},
        {.first = "--name", .second = "--name", .value = "foo", .canonical = "--name"},
        {.first = "--user", .second = "--user", .value = "root", .canonical = "--user"},
        {.first = "-u", .second = "-u", .value = "root", .canonical = "--user"},
        {.first = "--user", .second = "-u", .value = "root", .canonical = "--user"},
        {.first = "-u", .second = "--user", .value = "root", .canonical = "--user"},
        {.first = "--state", .second = "--state", .value = "R", .canonical = "--state"},
        {.first = "-s", .second = "-s", .value = "R", .canonical = "--state"},
        {.first = "--state", .second = "-s", .value = "R", .canonical = "--state"},
        {.first = "-s", .second = "--state", .value = "R", .canonical = "--state"},
        {.first = "--ppid", .second = "--ppid", .value = "1", .canonical = "--ppid"},
        {.first = "--uid", .second = "--uid", .value = "0", .canonical = "--uid"},
        {.first = "--min-rss", .second = "--min-rss", .value = "10", .canonical = "--min-rss"},
        {.first = "--max-rss", .second = "--max-rss", .value = "20", .canonical = "--max-rss"},
        {.first = "--min-threads", .second = "--min-threads", .value = "1", .canonical = "--min-threads"},
        {.first = "--max-threads", .second = "--max-threads", .value = "2", .canonical = "--max-threads"},
        {.first = "--cmdline", .second = "--cmdline", .value = "a", .canonical = "--cmdline"},
        {.first = "--exec-path", .second = "--exec-path", .value = "/bin", .canonical = "--exec-path"},
        {.first = "--name-regex", .second = "--name-regex", .value = "a", .canonical = "--name-regex"},
        {.first = "--cmdline-regex", .second = "--cmdline-regex", .value = "a", .canonical = "--cmdline-regex"},
        {.first = "--exec-path-regex", .second = "--exec-path-regex", .value = "a", .canonical = "--exec-path-regex"},
        {.first = "--min-vm", .second = "--min-vm", .value = "10", .canonical = "--min-vm"},
        {.first = "--max-vm", .second = "--max-vm", .value = "20", .canonical = "--max-vm"},
        {.first = "--min-priority", .second = "--min-priority", .value = "0", .canonical = "--min-priority"},
        {.first = "--max-priority", .second = "--max-priority", .value = "19", .canonical = "--max-priority"},
    });
    for (const auto& [first, second, value, canonical] : cases) {
        expectParse({"list", first, value, second, value}, {canonical + " was given more than once."});
    }
    for (const auto& [option, value] : connectionFilters) {
        expectParse({"list", option, value, option, value}, {std::string(option) + " was given more than once."});
    }
    expectParse({"show", "--pid", "1", "-p", "2"}, {"--pid was given more than once."});
    expectParse({"show", "1", "-p", "bad"}, {"--pid was given more than once."});
    expectParse({"list", "-p", "1", "--pid"}, {"--pid was given more than once."});

    // Non-filter options keep the last value.
    auto listArgv = makeArgv({
        "processAnalyzer", "list",
        "--sort-by", "pid", "--sort-by", "rss",
        "--sort-order", "asc", "--sort-order", "desc",
        "--columns", "pid", "--columns", "name",
        "-o", "csv", "--output", "json",
        "--brief", "-b", "--no-truncate-cmdline", "--no-truncate-cmdline",
    });
    const auto list = parseCommandLine(static_cast<int>(listArgv.size()), listArgv);
    ASSERT_TRUE(list);
    EXPECT_EQ(list->sortBy, ProcessSortField::rss);
    EXPECT_EQ(list->sortOrder, SortOrder::desc);
    EXPECT_EQ(list->selectedColumns, std::vector<std::string>{"name"});
    EXPECT_EQ(list->outputFormat, "json");

    for (const std::string command : {"summary", "top", "system"}) {
        SCOPED_TRACE(command);
        for (const auto* format : {"table", "csv", "ndjson", "vertical", "tree"}) {
            const auto argv = makeArgv({"processAnalyzer", command, "-o", format, "--output=JSON"});
            const auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
            EXPECT_TRUE(parsed && parsed->outputFormat == "json") << format;
        }
        const auto error = " cannot be used with the '" + command + "' command.";
        expectParse({command, "--output=json", "-o", "CSV"}, {"-o CSV" + error});
        expectParse({command, "-o", "table", "--help"}, {"-o table" + error});
        expectParse({command, "-o", "text", "--output=json"}, {"-o text" + error});
        expectParse({command, "-o", "table", "--output=xml", "-o", "json"}, {"--output xml" + error});
    }

    auto fieldArgv = makeArgv({"processAnalyzer", "list", "--field", "pid", "--field", "name"});
    const auto field = parseCommandLine(static_cast<int>(fieldArgv.size()), fieldArgv);
    ASSERT_TRUE(field);
    EXPECT_EQ(field->singleField, "name");

    auto topArgv = makeArgv({"processAnalyzer", "top", "--count", "5", "--count", "10", "--watch", "1", "--watch", "3"});
    const auto top = parseCommandLine(static_cast<int>(topArgv.size()), topArgv);
    ASSERT_TRUE(top);
    EXPECT_EQ(top->topCount, 10);
    EXPECT_EQ(top->watchIntervalSeconds, 3);

    auto showArgv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--network", "--network", "--perf", "100", "--perf", "300"});
    const auto show = parseCommandLine(static_cast<int>(showArgv.size()), showArgv);
    ASSERT_TRUE(show);
    EXPECT_TRUE(show->showNetworkConnections);
    EXPECT_EQ(show->perfDurationMs, 300);

    auto perfResetArgv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--perf", "100", "--perf"});
    const auto perfReset = parseCommandLine(static_cast<int>(perfResetArgv.size()), perfResetArgv);
    ASSERT_TRUE(perfReset);
    EXPECT_EQ(perfReset->perfDurationMs, ParsedArguments::kDefaultPerfDurationMs);
}

TEST_F(OptionScopeTest, RefusesUnsupportedOptionBeforeJudgingValue) {
    expectParse({"system", "--state", "Q"}, {"--state cannot be used with the 'system' command."});
    expectParse({"system", "--state"}, {"--state cannot be used with the 'system' command."});
    expectParse({"show", "1", "--name-regex", "["}, {"--name-regex cannot be used with the 'show' command."});
    expectParse({"list", "--perf", "0"}, {"--perf cannot be used with the 'list' command."});
    expectParse({"system", "--brief=yes"}, {"--brief cannot be used with the 'system' command."});
    expectParse({"summary", "--network", "8080"}, {"--network cannot be used with the 'summary' command."});
    expectParse({"top", "--network", "8080"}, {"--network cannot be used with the 'top' command."});
}

TEST_F(OptionScopeTest, ChecksConflictingOptions) {
    struct Case {
        std::vector<std::string> args;
        std::string_view option;
        std::string_view conflict;
    };
    const auto cases = std::to_array<Case>({
        {.args = {"top", "--output", "json", "--watch"}, .option = "--watch", .conflict = "--output json"},
        {.args = {"system", "--watch", "1", "-o", "JSON"}, .option = "--watch", .conflict = "--output json"},
        {.args = {"top", "-o", "table", "--watch", "-o", "json"},
         .option = "--watch cannot be combined with", .conflict = "--output json"},
        {.args = {"top", "--io", "--mem"}, .option = "--io", .conflict = "--mem"},
        {.args = {"top", "--io", "--mem", "--watch", "-o", "json"}, .option = "--io", .conflict = "--mem"},
        {.args = {"list", "--output", "json", "--field", "pid"}, .option = "--field", .conflict = "--output"},
        {.args = {"list", "--field", "pid", "--output", "table"}, .option = "--field", .conflict = "--output"},
        {.args = {"pid", "1", "--field", "pid", "--columns", "pid"}, .option = "--field", .conflict = "--columns"},
        {.args = {"show", "1", "--field", "pid", "--columns", "pid", "-o", "tree"},
         .option = "--field", .conflict = "--output"},
        {.args = {"list", "--columns", "pid", "--output", "vertical"}, .option = "--columns", .conflict = "--output vertical"},
        {.args = {"list", "--output", "tree", "--columns", "rss"}, .option = "--columns", .conflict = "--output tree"},
        {.args = {"show", "--pid", "1", "--threads", "--output", "json"}, .option = "--threads", .conflict = "--output json"},
        {.args = {"show", "1", "--threads", "--environment", "-o", "json"},
         .option = "--environment", .conflict = "--output json"},
        {.args = {"show", "--pid", "1", "--output", "table", "--children"}, .option = "--children", .conflict = "--output table"},
        {.args = {"show", "--pid", "1", "--perf", "100", "-o", "csv"}, .option = "--perf", .conflict = "--output csv"},
        {.args = {"pid", "1", "--output", "ndjson", "--environment"}, .option = "--environment", .conflict = "--output ndjson"},
        {.args = {"pid", "1", "--network", "--output", "tree"}, .option = "--network", .conflict = "--output tree"},
        {.args = {"pid", "1", "--open-files", "--columns", "pid"}, .option = "--open-files", .conflict = "--columns"},
        {.args = {"pid", "1", "--field", "pid", "--maps"}, .option = "--maps", .conflict = "--field"},
        {.args = {"list", "--columns", "pid,pid"}, .option = "--columns", .conflict = "Duplicate column 'pid'"},
        {.args = {"list", "--columns", "PID,name, pid ", "--output", "json"}, .option = "--columns", .conflict = "Duplicate column 'pid'"},
        {.args = {"top", "--columns", "user,user"}, .option = "--columns", .conflict = "Duplicate column 'user'"},
    });

    for (const auto& [args, option, conflict] : cases) {
        expectParse(args, {option, conflict, "'" + args.front() + "' command"});
    }

    expectParse({"pid", "1", "--threads", "--output", "vertical"});
    expectParse({"list", "--brief", "--columns", "pid"});
    for (const char* format : {"table", "csv", "json", "ndjson", "tree", "vertical"}) {
        expectParse({"list", "--no-truncate-cmdline", "--output", format});
    }
}

TEST_F(OptionScopeTest, ParsesUsageExamples) {
    // Shell wrappers and pipelines are stripped, and PID placeholders use example values.
    const auto examples = std::to_array<std::vector<std::string>>({
        {"list"},
        {"show", "1"},
        {"show", "--pid", "1"},
        {"system"},
        {"--help"},
        {"--version"},
        {"list", "--user", "www-data", "--sort-by", "rss", "--sort-order", "desc"},
        {"show", "--pid", "1", "--children", "--open-files"},
        {"system", "--watch", "1"},
        {"top"},
        {"top", "--columns", "user,cmdline"},
        {"top", "--columns", "user,cmdline", "--no-truncate-cmdline"},
        {"top", "--io", "--count", "10"},
        {"top", "--output", "json"},
        {"top", "--watch", "2"},
        {"top", "--user", "www-data", "--count", "10"},
        {"summary"},
        {"summary", "--output", "json"},
        {"signal", "4242", "TERM"},
        {"signal", "4242", "KILL"},
        {"signal", "4242", "9"},
        {"signal", "4242", "0"},
        {"renice", "4242", "10"},
        {"renice", "4242", "-5"},
        {"affinity", "4242", "0,2-3"},
        {"affinity", "4242", "0"},
        {"show", "--pid", "1", "--affinity"},
        {"show", "--pid", "1", "--descendants", "--env", "--maps", "--limits", "--cgroup"},
        {"show", "--pid", "1", "--environment"},
        {"list", "--brief", "--no-truncate-cmdline"},
        {"list", "--pid", "1"},
        {"list", "--ppid", "1"},
        {"list", "--name", "nginx"},
        {"list", "--user", "root"},
        {"list", "--uid", "1000"},
        {"list", "--state", "Z"},
        {"list", "--cmdline", "worker"},
        {"list", "--exec-path", "/usr/bin"},
        {"list", "--name-regex", "^(fire|chrom)"},
        {"list", "--name-regex", "^python3?$"},
        {"list", "--cmdline-regex", R"(\.py$)"},
        {"list", "--exec-path-regex", R"(/bin/python3(\.\d+)?$)"},
        {"list", "--min-rss", "51200"},
        {"list", "--max-rss", "102400"},
        {"list", "--min-vm", "1024"},
        {"list", "--max-vm", "524288"},
        {"list", "--min-threads", "4"},
        {"list", "--max-threads", "16"},
        {"list", "--min-priority", "0"},
        {"list", "--max-priority", "19"},
        {"list", "--local-port", "8080"},
        {"list", "--remote-port", "443"},
        {"list", "--remote-addr", "10.0.0"},
        {"list", "--remote-addr-regex", R"(^(::ffff:)?192\.168\.)"},
        {"list", "--net-protocol", "tcp"},
        {"list", "--net-state", "listen"},
        {"list", "--field", "pid"},
        {},
        {"list", "--name", "bash"},
        {"list", "--sort-by", "rss", "--sort-order", "desc"},
        {"list", "--user", "myuser", "--sort-by", "cpu-time", "--sort-order", "desc"},
        {"show", "--pid", "1234"},
        {"show", "--pid", "1234", "--children", "--threads", "--open-files", "--network"},
        {"list", "--name", "nginx", "--field", "pid"},
        {"show", "--pid", "1234", "--network"},
        {"list", "--user", "myuser", "--output", "json"},
        {"list", "--columns", "pid,name,state,rss", "--output", "csv"},
        {"list", "--output", "tree"},
        {"show", "--pid", "1", "--output", "vertical"},
        {"list", "--name", "nginx", "--sort-by", "rss", "--sort-order", "desc"},
        {"show", "--pid", "1", "--open-files", "--network"},
        {"list", "--user", "www-data", "--output", "json"},
    });

    testing::internal::CaptureStdout();
    printUsage();
    const std::string help = testing::internal::GetCapturedStdout();

    for (const auto& args : examples) {
        expectParse(args);
        for (const auto& arg : args) {
            if (arg.starts_with("--")) {
                EXPECT_TRUE(help.contains(arg + ' ') || help.contains(arg + ',')) << arg;
            }
        }
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineNoCommand) {
    std::vector<std::string> args = {"processAnalyzer"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineMultipleOptions) {
    std::vector<std::string> args = {
        "processAnalyzer", "list",
        "--name", testNameChrome,
        "-u", testUserUser1,
        "-s", std::string(1, testStateS),
        "--columns", "pid,name,cmdline",
        "--brief",
        "--no-truncate-cmdline",
        "--output", testOutputCsv,
        "--ppid", std::to_string(testPpidMultipleOptions),
    };
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().name.has_value());
        EXPECT_EQ(parsedArgs.value().name.value(), testNameChrome);
        ASSERT_TRUE(parsedArgs.value().user.has_value());
        EXPECT_EQ(parsedArgs.value().user.value(), testUserUser1);
        ASSERT_TRUE(parsedArgs.value().stateFilter.has_value());
        EXPECT_EQ(parsedArgs.value().stateFilter.value(), testStateS);
        ASSERT_EQ(parsedArgs.value().selectedColumns.size(), 3);
        EXPECT_EQ(parsedArgs.value().selectedColumns[0], "pid");
        EXPECT_EQ(parsedArgs.value().selectedColumns[1], "name");
        EXPECT_EQ(parsedArgs.value().selectedColumns[2], "cmdline");
        EXPECT_TRUE(parsedArgs.value().briefMode);
        EXPECT_TRUE(parsedArgs.value().noTruncateCmdline);
        ASSERT_TRUE(parsedArgs.value().outputFormat.has_value());
        EXPECT_EQ(parsedArgs.value().outputFormat, testOutputCsv);
        ASSERT_TRUE(parsedArgs.value().ppidFilter.has_value());
        EXPECT_EQ(parsedArgs.value().ppidFilter, testPpidMultipleOptions);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineRejectsInvalidColumns) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--columns", "pid,name,not-a-column"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, CwdIsValidColumn) {
    auto argv = makeArgv({"processAnalyzer", "list", "--columns", "pid,name,cwd"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_EQ(parsed->selectedColumns.size(), 3U);
    EXPECT_EQ(parsed->selectedColumns[2], "cwd");
}

TEST_F(ArgsTestFixture, ParseCommandLinePositionalPidCommand) {
    std::vector<std::string> args = {"processAnalyzer", "pid", std::to_string(testPid), "--threads"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "pid");
        ASSERT_TRUE(parsedArgs.value().pid.has_value());
        EXPECT_EQ(parsedArgs.value().pid.value(), testPid);
        EXPECT_TRUE(parsedArgs.value().showThreads);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLinePositionalNameCommand) {
    std::vector<std::string> args = {"processAnalyzer", "name", testNameFirefox};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs.value().command, "name");
    ASSERT_TRUE(parsedArgs.value().name.has_value());
    EXPECT_EQ(parsedArgs.value().name.value(), testNameFirefox);
}

TEST_F(ArgsTestFixture, ParseCommandLinePositionalUserCommand) {
    std::vector<std::string> args = {"processAnalyzer", "user", testUserRoot};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "user");
        ASSERT_TRUE(parsedArgs.value().user.has_value());
        EXPECT_EQ(parsedArgs.value().user.value(), testUserRoot);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
    }
}

TEST_F(ArgsTestFixture, ParseCommandLinePidCommandRejectsPpidFilter) {
    std::vector<std::string> args = {"processAnalyzer", "pid", std::to_string(testPidReject), "--ppid", std::to_string(testPpidReject)};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineRejectsOutOfRangeLongPid) {
    // Using a value that exceeds typical int limits for PID.
    // The exact limit depends on the system, but this should be large enough
    // to test potential overflow or validation issues.
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", maxLlStr}; // Max long long
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineRejectsOutOfRangePositionalPid) {
    // Using a value that exceeds typical int limits for PID.
    std::vector<std::string> args = {"processAnalyzer", "pid", maxLlStr}; // Max long long
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineRejectsOutOfRangePpid) {
    // Using a value that exceeds typical int limits for PPID.
    std::vector<std::string> args = {"processAnalyzer", "list", "--ppid", minLlStr}; // Min long long
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

// Tests for the expanded sort-field mappings added in Cycle 2
TEST_F(ArgsTestFixture, SortByCmdline) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "cmdline"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::cmdline);
}

TEST_F(ArgsTestFixture, SortByExecPath) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "exec-path"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::executablePath);
}

TEST_F(ArgsTestFixture, SortByCwd) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "cwd"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::cwd);
}

TEST_F(ArgsTestFixture, SortByCpuTime) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "cpu-time"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::cpuTime);
}

TEST_F(ArgsTestFixture, SortByCpuUserTime) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "cpu-user-time"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::cpuUserTime);
}

TEST_F(ArgsTestFixture, SortByCpuKernelTime) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "cpu-kernel-time"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::cpuKernelTime);
}

TEST_F(ArgsTestFixture, SortByIoRead) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "io-read"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::ioReadBytes);
}

TEST_F(ArgsTestFixture, SortByIoWrite) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "io-write"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::ioWriteBytes);
}

TEST_F(ArgsTestFixture, SortByPriority) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "priority"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::priority);
}

TEST_F(ArgsTestFixture, SortByUid) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "uid"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::uid);
}

TEST_F(ArgsTestFixture, SortByUser) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "user"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::user);
}

TEST_F(ArgsTestFixture, SortByRss) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "rss"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::rss);
}

TEST_F(ArgsTestFixture, SortByVm) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "vm"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::vmsize);
}

TEST_F(ArgsTestFixture, SortByState) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "state"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::state);
}

TEST_F(ArgsTestFixture, SortByPpid) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "ppid"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::ppid);
}

TEST_F(ArgsTestFixture, SortByThreads) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "threads"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::threads);
}

TEST_F(ArgsTestFixture, SortByStartTime) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "start-time"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->sortBy.has_value());
    EXPECT_EQ(parsed->sortBy.value(), ProcessSortField::startTime);
}

TEST_F(ArgsTestFixture, MinRssIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-rss", "1024"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->minRssKb.has_value());
    EXPECT_EQ(parsed->minRssKb.value(), 1024LL);
}

TEST_F(ArgsTestFixture, MaxRssIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--max-rss", "8192"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->maxRssKb.has_value());
    EXPECT_EQ(parsed->maxRssKb.value(), 8192LL);
}

TEST_F(ArgsTestFixture, MinRssRejectsMultipleLeadingSigns) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-rss", "+-1"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MinThreadsIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-threads", "4"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->minThreads.has_value());
    EXPECT_EQ(parsed->minThreads.value(), 4L);
}

TEST_F(ArgsTestFixture, MaxThreadsIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--max-threads", "16"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->maxThreads.has_value());
    EXPECT_EQ(parsed->maxThreads.value(), 16L);
}

TEST_F(ArgsTestFixture, UidFilterIsSet) {
    constexpr uint32_t kTestUid = 1000;
    auto argv = makeArgv({"processAnalyzer", "list", "--uid", "1000"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->uidFilter.has_value());
    EXPECT_EQ(parsed->uidFilter.value(), kTestUid);
}

TEST_F(ArgsTestFixture, CmdlineFilterIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--cmdline", "--config"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->cmdlineFilter.has_value());
    EXPECT_EQ(parsed->cmdlineFilter.value(), "--config");
}

TEST_F(ArgsTestFixture, MinVmFilterIsSet) {
    constexpr long long kMinVm = 4096LL;
    auto argv = makeArgv({"processAnalyzer", "list", "--min-vm", "4096"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->minVmKb.has_value());
    EXPECT_EQ(parsed->minVmKb.value(), kMinVm);
}

TEST_F(ArgsTestFixture, MaxVmFilterIsSet) {
    constexpr long long kMaxVm = 524288LL;
    auto argv = makeArgv({"processAnalyzer", "list", "--max-vm", "524288"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->maxVmKb.has_value());
    EXPECT_EQ(parsed->maxVmKb.value(), kMaxVm);
}

TEST_F(ArgsTestFixture, MinPriorityFilterIsSet) {
    constexpr int kMinPriority = 0;
    auto argv = makeArgv({"processAnalyzer", "list", "--min-priority", "0"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->minPriority.has_value());
    EXPECT_EQ(parsed->minPriority.value(), kMinPriority);
}

TEST_F(ArgsTestFixture, MinPriorityRejectsMultipleLeadingSigns) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-priority", "+-1"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MaxPriorityFilterIsSet) {
    constexpr int kMaxPriority = 19;
    auto argv = makeArgv({"processAnalyzer", "list", "--max-priority", "19"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->maxPriority.has_value());
    EXPECT_EQ(parsed->maxPriority.value(), kMaxPriority);
}

TEST_F(ArgsTestFixture, EnvFlagIsSet) {
    for (const std::string option : {"--env", "--environment"}) {
        SCOPED_TRACE(option);
        auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", option});
        auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
        ASSERT_TRUE(parsed.has_value());
        EXPECT_TRUE(parsed->showEnv);
        EXPECT_FALSE(parsed->showMemoryMaps);
    }
}

TEST_F(ArgsTestFixture, MapsFlagIsSet) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--maps"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showMemoryMaps);
}

TEST_F(ArgsTestFixture, EnvFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--env"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MapsFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--maps"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ChildrenFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--children"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ThreadsFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--threads"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, LimitsFlagIsSet) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--limits"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showLimits);
}

TEST_F(ArgsTestFixture, CgroupFlagIsSet) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--cgroup"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showCgroupInfo);
}

TEST_F(ArgsTestFixture, PerfFlagIsSet) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--perf"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showPerf);
    EXPECT_EQ(parsed->perfDurationMs, 200);
}

TEST_F(ArgsTestFixture, PerfFlagWithCustomDuration) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--perf", "500"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showPerf);
    EXPECT_EQ(parsed->perfDurationMs, 500);
}

TEST_F(ArgsTestFixture, PerfFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--perf"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, TopRejectsNonJsonOutputFormat) {
    auto argv = makeArgv({"processAnalyzer", "top", "--output", "csv"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, SystemRejectsNonJsonOutputFormat) {
    auto argv = makeArgv({"processAnalyzer", "system", "--output", "vertical"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, TopAcceptsJsonOutputFormat) {
    auto argv = makeArgv({"processAnalyzer", "top", "--output", "json"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->command, "top");
    ASSERT_TRUE(parsed->outputFormat.has_value());
    EXPECT_EQ(parsed->outputFormat.value(), "json");
}

TEST_F(ArgsTestFixture, SystemAcceptsJsonOutputFormat) {
    auto argv = makeArgv({"processAnalyzer", "system", "--output", "json"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->command, "system");
    ASSERT_TRUE(parsed->outputFormat.has_value());
    EXPECT_EQ(parsed->outputFormat.value(), "json");
}

TEST_F(ArgsTestFixture, ParseNameRegexValidPattern) {
    auto argv = makeArgv({"processAnalyzer", "list", "--name-regex", "fire.*"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->nameRegexPattern.has_value());
    EXPECT_EQ(parsed->nameRegexPattern.value(), "fire.*");
}

TEST_F(ArgsTestFixture, ParseCmdlineRegexValidPattern) {
    auto argv = makeArgv({"processAnalyzer", "list", "--cmdline-regex", "^/usr/bin/"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->cmdlineRegexPattern.has_value());
    EXPECT_EQ(parsed->cmdlineRegexPattern.value(), "^/usr/bin/");
}

TEST(CompileFilterRegexTest, AnchorsInLookaheadsSeeTheWholeText) {
    const std::string text = "forked worker";
    for (const std::string pattern : {
             "(?=^worker)worker", "(?!^)worker", R"(k(?=\B))", R"(k(?=\b))",
             "[^f]+(?=^worker)", "work(?=er$)", "work(?!er)", "(?!f)work", "(?=.*er)work",
             "(?!worker)work", "(?=world)work", "d (?!.*er)", R"(\(?=er)", R"((?=\)|w)worker)",
             "absent|d(?=.*er)", "(?=.*absent)f|work", R"(absent|k(?=\b)|gone)", "(?=^worker)w||gone",
             "(?:k(?=.*er)|gone)x", R"((?:k(?=\b)|gone))", R"(k(?=(?:\b)))",
         }) {
        SCOPED_TRACE(pattern);
        const auto regex = compileFilterRegex(pattern);
        ASSERT_TRUE(regex.has_value());
        EXPECT_NE(static_cast<unsigned>(regex->flags() & std::regex_constants::__polynomial), 0U);
        EXPECT_EQ(std::regex_search(text, *regex), std::regex_search(text, std::regex(pattern)));
    }
}

TEST(CompileFilterRegexTest, StopsBehindAMatchNearTheStart) {
    constexpr std::size_t fillLength = 1'000;
    const std::string start = "/usr/bin/java -cp ";
    std::string text = start + std::string(fillLength, 'x');
    std::ptrdiff_t last = 0;
    const auto characters = text | std::views::transform([&](char& character) -> char& {
        last = std::max(last, &character - text.data());
        return character;
    });
    for (const std::string pattern : {R"(java(?=\s+-cp)\s|^python)", R"(java(?=\s+-cp)|python)"}) {
        SCOPED_TRACE(pattern);
        last = 0;
        const auto regex = compileFilterRegex(pattern);
        ASSERT_TRUE(regex.has_value());
        EXPECT_TRUE(std::regex_search(characters.begin(), characters.end(), *regex));
        EXPECT_LT(last, std::ssize(start));
    }
}

TEST_F(ArgsTestFixture, ParseExecPathSubstring) {
    auto argv = makeArgv({"processAnalyzer", "list", "--exec-path", "/usr/bin"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->executablePathFilter.has_value());
    EXPECT_EQ(parsed->executablePathFilter.value(), "/usr/bin");
}

TEST_F(ArgsTestFixture, ParseExecPathRegexValidPattern) {
    auto argv = makeArgv({"processAnalyzer", "list", "--exec-path-regex", "^/usr/bin/.*"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->executablePathRegexPattern.has_value());
    EXPECT_EQ(parsed->executablePathRegexPattern.value(), "^/usr/bin/.*");
}

TEST_F(ArgsTestFixture, ParseRemotePort) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-port", "443"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkRemotePort.has_value());
    EXPECT_EQ(parsed->networkRemotePort.value(), 443);
}

TEST_F(ArgsTestFixture, ParseRemoteAddrSubstring) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-addr", "10.0.0"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkRemoteAddrFilter.has_value());
    EXPECT_EQ(parsed->networkRemoteAddrFilter.value(), "10.0.0");
}

TEST_F(ArgsTestFixture, ParseRemoteAddrRegexValidPattern) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-addr-regex", "^192\\.168\\."});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkRemoteAddrRegexPattern.has_value());
    EXPECT_EQ(parsed->networkRemoteAddrRegexPattern.value(), "^192\\.168\\.");
}

TEST_F(ArgsTestFixture, ParseNetProtocolUppercasesInput) {
    auto argv = makeArgv({"processAnalyzer", "list", "--net-protocol", "tcp"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkProtocol.has_value());
    EXPECT_EQ(parsed->networkProtocol.value(), "TCP");
}

TEST_F(ArgsTestFixture, ParseNetStateUppercasesInput) {
    auto argv = makeArgv({"processAnalyzer", "list", "--net-state", "listen"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkState.has_value());
    EXPECT_EQ(parsed->networkState.value(), "LISTEN");
}

TEST_F(ArgsTestFixture, NetworkFilterRejectedForShowCommand) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--net-state", "LISTEN"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ParseTopWithNameAndUserFilters) {
    auto argv = makeArgv({"processAnalyzer", "top", "--name", "firefox", "--user", "root"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->command, "top");
    ASSERT_TRUE(parsed->name.has_value());
    EXPECT_EQ(parsed->name.value(), "firefox");
    ASSERT_TRUE(parsed->user.has_value());
    EXPECT_EQ(parsed->user.value(), "root");
}

TEST_F(ArgsTestFixture, ParseShowWithDescendants) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--descendants"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showDescendants);
}

TEST_F(ArgsTestFixture, DescendantsFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--descendants"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ParseShowWithAffinity) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--affinity"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showAffinity);
}

TEST_F(ArgsTestFixture, AffinityFlagWithListCommandReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--affinity"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

// The built-in --help text must document the top command's options so users can
// discover them without reading docs/usage.md; --watch applies to top as well.
TEST(PrintUsageTest, DocumentsTopOptions) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("--count"), std::string::npos);
    EXPECT_NE(out.find("--io"), std::string::npos);
    EXPECT_NE(out.find("--mem"), std::string::npos);
    EXPECT_TRUE(out.contains("In top, they take the place of the name."));
    // The --watch line must name the top command, not only system.
    const std::string::size_type watchPos = out.find("--watch");
    ASSERT_NE(watchPos, std::string::npos);
    const std::string::size_type lineEnd = out.find('\n', watchPos);
    EXPECT_NE(out.substr(watchPos, lineEnd - watchPos).find("top"), std::string::npos);
}

TEST(PrintUsageTest, DocumentsNdjsonOutputFormat) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    const auto start = out.find("-o, --output <format>");
    ASSERT_NE(start, std::string::npos);
    const auto line = out.substr(start, out.find('\n', start) - start);
    for (const char* format : {"table", "vertical", "csv", "json", "ndjson", "tree"}) {
        EXPECT_TRUE(std::regex_search(line, std::regex(std::string("\\b") + format + "\\b"))) << format << ": " << line;
    }
    EXPECT_TRUE(out.contains("Each value must name a listed format. The last value counts."));
    EXPECT_TRUE(out.contains("For top, system, and summary, the last format must be json."));
}

TEST(PrintUsageTest, DistinguishesInspectionOptionsFromConnectionFilters) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  show <pid> +[^\n]*show --pid <pid>)"))) << out;
    const auto start = out.find("Inspection options");
    ASSERT_NE(start, std::string::npos);
    const auto inspection = out.substr(start, out.find("\n\n", start) - start);
    for (const auto* option : {"show", "pid", "--children", "--perf [ms]", "--network"}) {
        EXPECT_TRUE(inspection.contains(option)) << option;
    }
    EXPECT_FALSE(inspection.contains("--local-port"));
    const auto filters = out.find("Connection filters for list, name and user");
    ASSERT_NE(filters, std::string::npos);
    EXPECT_NE(out.find("--local-port <port>", filters), std::string::npos);
}

TEST(PrintUsageTest, DocumentsSummaryCommand) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    const auto summary = out.find("summary [--output json]");
    ASSERT_NE(summary, std::string::npos);
    EXPECT_NE(out.find("readable processes", summary), std::string::npos);
    EXPECT_NE(out.find("shared pages", summary), std::string::npos);
}

// The --field scalar output option must be advertised so users can discover it
// without reading docs/usage.md.
TEST(PrintUsageTest, DocumentsBriefAndNoTruncateCmdline) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    const auto briefPos = out.find("-b, --brief");
    ASSERT_NE(briefPos, std::string::npos);
    const auto briefLine = out.substr(briefPos, out.find('\n', briefPos) - briefPos);
    EXPECT_TRUE(briefLine.contains("short")) << briefLine;
    EXPECT_TRUE(briefLine.contains("list")) << briefLine;
    EXPECT_TRUE(briefLine.contains("name")) << briefLine;
    EXPECT_TRUE(briefLine.contains("user")) << briefLine;

    const auto cmdPos = out.find("--no-truncate-cmdline");
    ASSERT_NE(cmdPos, std::string::npos);
    const auto cmdNext = out.find("\n  -", cmdPos);
    const auto cmdHelp = out.substr(cmdPos, cmdNext - cmdPos);
    EXPECT_TRUE(cmdHelp.contains("cmdline")) << cmdHelp;
    EXPECT_TRUE(cmdHelp.contains("table")) << cmdHelp;
    EXPECT_TRUE(cmdHelp.contains("tree")) << cmdHelp;
    EXPECT_TRUE(cmdHelp.contains("up to 128 KiB")) << cmdHelp;
    EXPECT_TRUE(cmdHelp.contains("Searches and sorts")) << cmdHelp;
}

TEST(PrintUsageTest, DocumentsFieldOption) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("--field"), std::string::npos);
    EXPECT_TRUE(out.contains("line breaks"));
    EXPECT_TRUE(out.contains("--output ndjson"));
}

TEST(PrintUsageTest, ListsEveryColumnAndSortKeyWithinWidth) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string help = testing::internal::GetCapturedStdout();

    constexpr std::size_t maxHelpWidth = 101;
    std::istringstream lines(help);
    for (std::string line; std::getline(lines, line);) {
        EXPECT_LE(line.size(), maxHelpWidth) << line;
        EXPECT_FALSE(line.ends_with(' ')) << line;
    }

    constexpr std::size_t indentWidth = 27;
    const std::string continuation = "\n" + std::string(indentWidth, ' ');
    const auto unwrapped = utils::replaceAll(help, continuation, " ");

    std::vector<std::string> expectedColumns;
    for (const auto name : columnNames()) expectedColumns.emplace_back(name);
    EXPECT_TRUE(unwrapped.contains("Valid: " + utils::join(expectedColumns, ", ") + "\n")) << help;

    std::vector<std::string> expectedSortKeys;
    for (const auto& spec : sortFieldSpecs()) expectedSortKeys.emplace_back(spec.name);
    EXPECT_TRUE(unwrapped.contains("Sort processes by a specific field (" + utils::join(expectedSortKeys, ", ") + ")\n"))
        << help;
}

// The summary command parses to a recognized command (not an "unknown command"
// error), so the dispatcher in main() reaches the aggregation path.
TEST_F(ArgsTestFixture, ParseSummaryCommand) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "summary"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs->command, "summary");
}

TEST(HasStaticProcessFilterTest, FalseWhenNoFilterSet) {
    ParsedArguments args;
    args.command = "top";
    EXPECT_FALSE(hasStaticProcessFilter(args));
}

TEST_F(ArgsTestFixture, ParseSignalCommandWithSignalName) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "TERM"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs->command, "signal");
    ASSERT_TRUE(parsedArgs->pid.has_value());
    EXPECT_EQ(parsedArgs->pid.value(), testPid);
    ASSERT_TRUE(parsedArgs->signalNumber.has_value());
    EXPECT_EQ(parsedArgs->signalNumber.value(), SIGTERM);
}

TEST_F(ArgsTestFixture, ParseSignalCommandAcceptsSigPrefixAndCase) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "sigKILL"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    ASSERT_TRUE(parsedArgs->signalNumber.has_value());
    EXPECT_EQ(parsedArgs->signalNumber.value(), SIGKILL);
}

TEST_F(ArgsTestFixture, ParseSignalCommandWithNumber) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "9"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    ASSERT_TRUE(parsedArgs->signalNumber.has_value());
    EXPECT_EQ(parsedArgs->signalNumber.value(), SIGKILL); // signal 9 == SIGKILL
}

TEST_F(ArgsTestFixture, ParseSignalCommandAllowsZeroAsExistenceProbe) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "0"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    ASSERT_TRUE(parsedArgs->signalNumber.has_value());
    EXPECT_EQ(parsedArgs->signalNumber.value(), 0);
}

TEST_F(ArgsTestFixture, PrintUsageMentionsSignalCommand) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();
    EXPECT_NE(out.find("signal"), std::string::npos);
}

TEST_F(ArgsTestFixture, ParseReniceCommandWithPositiveNice) {
    constexpr int kNice = 19;
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234", "19"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs->command, "renice");
    ASSERT_TRUE(parsedArgs->pid.has_value());
    EXPECT_EQ(parsedArgs->pid.value(), testPid);
    ASSERT_TRUE(parsedArgs->niceValue.has_value());
    EXPECT_EQ(parsedArgs->niceValue.value(), kNice);
}

TEST_F(ArgsTestFixture, ParseReniceCommandWithNegativeNice) {
    constexpr int kNice = -20;
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234", "-20"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    ASSERT_TRUE(parsedArgs->niceValue.has_value());
    EXPECT_EQ(parsedArgs->niceValue.value(), kNice);
}

TEST_F(ArgsTestFixture, ParseAffinityCommandSingleCpu) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity", "1234", "2"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    EXPECT_EQ(parsedArgs->command, "affinity");
    ASSERT_TRUE(parsedArgs->pid.has_value());
    EXPECT_EQ(parsedArgs->pid.value(), testPid);
    ASSERT_TRUE(parsedArgs->affinityCpus.has_value());
    EXPECT_EQ(parsedArgs->affinityCpus.value(), (std::vector<int>{2}));
}

TEST_F(ArgsTestFixture, ParseAffinityCommandListWithRangeSortedUnique) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity", "1234", "3,0,2-3"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_TRUE(parsedArgs.has_value());
    ASSERT_TRUE(parsedArgs->affinityCpus.has_value());
    // 3,0,2-3 -> {0,2,3} sorted and de-duplicated.
    EXPECT_EQ(parsedArgs->affinityCpus.value(), (std::vector<int>{0, 2, 3}));
}

class OptionValueTest : public ArgsTestFixture {
protected:
    void SetUp() override {
        ArgsTestFixture::SetUp();
        originalError = std::cerr.rdbuf(error.rdbuf());
    }

    void TearDown() override {
        std::cerr.rdbuf(originalError);
        ArgsTestFixture::TearDown();
    }

    std::optional<ParsedArguments> parse(std::vector<std::string> args) {
        error.str("");
        args.insert(args.begin(), "processAnalyzer");
        const auto argv = makeArgv(args);
        return parseCommandLine(static_cast<int>(argv.size()), argv);
    }

    std::string lastError() const { return error.str(); }

    void expectRejection(const std::vector<std::string>& args,
                         std::initializer_list<std::string_view> diagnostics) {
        SCOPED_TRACE(testing::PrintToString(args));
        EXPECT_FALSE(parse(args));
        const auto message = error.str();
        EXPECT_TRUE(message.starts_with("Error: ")) << message;
        EXPECT_EQ(std::ranges::count(message, '\n'), 1) << message;
        for (const auto diagnostic : diagnostics) {
            EXPECT_TRUE(message.contains(diagnostic)) << message;
        }
    }

private:
    std::ostringstream error;
    std::streambuf* originalError = nullptr;
};

TEST_F(OptionValueTest, AcceptsEveryOptionInHelp) {
    const auto commands = std::to_array<std::vector<std::string>>({
        {"list"}, {"show", "1"}, {"top"}, {"system"}, {"summary"}, {"pid", "1"},
        {"name", "worker"}, {"user", "root"}, {"signal", "1", "0"}, {"renice", "1", "5"}, {"affinity", "1", "0"},
    });
    const auto accepted = [&](const std::string& option) {
        for (auto args : commands) {
            args.push_back(option);
            if (parse(args)) return true;
            args.emplace_back();
            for (const auto* value : {"1", "pid", "R", "asc", "json", "tcp", "listen"}) {
                args.back() = value;
                if (parse(args)) return true;
            }
        }
        return false;
    };

    testing::internal::CaptureStdout();
    printUsage();
    std::istringstream lines(testing::internal::GetCapturedStdout());
    bool found = false;
    for (std::string line; std::getline(lines, line);) {
        if (!line.starts_with("  -")) continue;
        std::istringstream words(line);
        for (std::string option; words >> option && option.starts_with('-');) {
            if (option.ends_with(',')) option.pop_back();
            found = true;
            EXPECT_TRUE(accepted(option)) << option;
        }
    }
    EXPECT_TRUE(found);
}

TEST_F(OptionValueTest, SortKeysAreColumns) {
    for (const auto& [name, expectedField] : sortFieldSpecs()) {
        const std::string key(name);
        SCOPED_TRACE(key);
        const auto columns = parse({"list", "--sort-by", key, "--columns", key});
        ASSERT_TRUE(columns);
        EXPECT_EQ(columns->sortBy, expectedField);
        EXPECT_EQ(columns->selectedColumns, std::vector<std::string>{key});
        const auto field = parse({"list", "--field", key});
        ASSERT_TRUE(field);
        EXPECT_EQ(field->singleField, key);
    }
}

TEST_F(OptionValueTest, RefusesMissingAndInvalidValues) {
    struct Case {
        std::string option;
        std::string invalidValue = "abc";
    };
    for (const auto& [option, invalid] : std::to_array<Case>({
             {.option = "--pid"}, {.option = "--ppid"}, {.option = "--uid"}, {.option = "--local-port"},
             {.option = "--min-rss"}, {.option = "--max-rss"}, {.option = "--min-vm"}, {.option = "--max-vm"},
             {.option = "--min-threads"}, {.option = "--max-threads"}, {.option = "--min-priority"}, {.option = "--max-priority"},
             {.option = "--sort-by"}, {.option = "--sort-order"}, {.option = "--columns"}, {.option = "--field"},
             {.option = "--output"}, {.option = "--net-protocol"}, {.option = "--net-state"},
             {.option = "--state", .invalidValue = "RS"}, {.option = "--count", .invalidValue = "0"},
             {.option = "--name-regex", .invalidValue = "["}, {.option = "--cmdline-regex", .invalidValue = "["},
             {.option = "--exec-path-regex", .invalidValue = "("}, {.option = "--remote-addr-regex", .invalidValue = "("},
         })) {
        const std::string command = option == "--count" ? "top" : "list";
        expectRejection({command, option}, {option + " requires a"});
        expectRejection({command, option, invalid}, {"'" + invalid + "'"});
    }
    for (const std::string option : {"--name", "--user", "--cmdline", "--exec-path", "--remote-addr", "--remote-port"}) {
        expectRejection({"list", option}, {option + " requires a"});
    }
    for (const std::string columns : {"", "pid,", "pid,,name"}) { // from an empty variable in a script
        expectRejection({"list", "--columns=" + columns}, {"Invalid column ''"});
    }
    expectRejection({"list", "--columns", "pid,pid,bad"}, {"Duplicate column 'pid'"});
    expectRejection({"list", "--columns", "pid,bad,pid"}, {"Invalid column 'bad'"});
    expectRejection({"top", "--io", "--mem", "--count", "0"}, {"Invalid value for --count '0'"});
    expectRejection({"show"}, {"'show' command requires a PID"});
    expectRejection({"show", "--threads", "--field", "pid"}, {"'show' command requires a PID"});
}

TEST_F(OptionValueTest, RefusesMissingAndInvalidOperands) {
    expectRejection({"lsti"}, {"Unknown command 'lsti'"});
    expectRejection({"name"}, {"'name' command requires a process name"});
    expectRejection({"user"}, {"'user' command requires a username"});
    for (const std::string command : {"pid", "signal", "renice", "affinity"}) {
        expectRejection({command}, {"'" + command + "' command requires a PID value"});
        expectRejection({command, "notapid"}, {"Invalid PID 'notapid'"});
    }
    struct Case {
        std::string command;
        std::string missing;
        std::string invalid;
        std::vector<std::string> values;
    };
    for (const auto& [command, missing, invalid, values] : std::to_array<Case>({
             {.command = "signal", .missing = "'signal' command requires a signal name or number", .invalid = "Invalid signal",
              .values = {"NOPE", "999", "-1"},},
             {.command = "renice", .missing = "'renice' command requires a nice value (-20..19)", .invalid = "Invalid nice value",
              .values = {"20", "-21", "lots", "+-5", "+"},},
             {.command = "affinity", .missing = "'affinity' command requires a CPU list (e.g. 0,2-3)", .invalid = "Invalid CPU list",
              .values = {"3-1", "0,x", "0-", "x-1"},},
         })) {
        expectRejection({command, "1234"}, {missing});
        for (const auto& value : values) {
            expectRejection({command, "1234", value}, {invalid, "'" + value + "'"});
        }
    }
}

TEST_F(OptionValueTest, PreservesTracingStopAndValidatesOtherStates) {
    for (const auto& [input, expected] : std::to_array<std::pair<const char*, char>>({
             {"t", 't'}, {"T", 'T'}, {"r", 'R'}, {"x", 'X'}, {"i", 'I'},
         })) {
        SCOPED_TRACE(input);
        const auto parsed = parse({"list", "--state", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->stateFilter, expected);
    }
    expectRejection({"list", "--state", "A"}, {"Invalid state", "'A'"});
}

TEST_F(OptionValueTest, RejectsNegativePpidMemoryAndThreadLimits) {
    for (const std::string option : {
             "--ppid", "--min-rss", "--max-rss", "--min-vm", "--max-vm", "--min-threads", "--max-threads",
         }) {
        const auto message = option == "--ppid" ? "Invalid PPID" : "Invalid value for " + option;
        expectRejection({"list", option, "-1"}, {message + " '-1'"});
        EXPECT_TRUE(parse({"list", option, "0"})) << option;
    }
}

TEST_F(OptionValueTest, AcceptsNegativePriorityFilters) {
    constexpr int deadlineTask = -101;
    constexpr int interruptThread = -51;
    const auto parsed = parse({"list", "--min-priority", "-101", "--max-priority", "-51"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->minPriority, deadlineTask);
    EXPECT_EQ(parsed->maxPriority, interruptThread);
}

TEST_F(OptionValueTest, AcceptsUnsignedUidThroughKernelMaximum) {
    for (const auto& [input, expected] : std::to_array<std::pair<const char*, uint32_t>>({
             {"0", 0U}, {"3000000000", 3000000000U}, {" +4294967294 ", 4294967294U},
         })) {
        SCOPED_TRACE(input);
        const auto parsed = parse({"list", "--uid", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->uidFilter, expected);
    }
    for (const char* input : {"4294967295", "4294967296", "3000000000x", "-1"}) {
        expectRejection({"list", "--uid", input}, {"Invalid UID", input});
    }
}

TEST_F(OptionValueTest, TextOptionsTakeAnyNextWordAndNameUserRejectDashes) {
    const auto parsed = parse({
        "list",
        "--name", "--brief",
        "-u", "--help",
        "--cmdline", "--watch",
        "--exec-path", "--user=root",
        "--name-regex", "-o",
        "--cmdline-regex", "--brief",
        "--exec-path-regex", "--output",
        "--remote-addr", "-b",
        "--remote-addr-regex", "--pid",
    });
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->name, "--brief");
    EXPECT_EQ(parsed->user, "--help");
    EXPECT_EQ(parsed->cmdlineFilter, "--watch");
    EXPECT_EQ(parsed->executablePathFilter, "--user=root");
    EXPECT_EQ(parsed->nameRegexPattern, "-o");
    EXPECT_EQ(parsed->cmdlineRegexPattern, "--brief");
    EXPECT_EQ(parsed->executablePathRegexPattern, "--output");
    EXPECT_EQ(parsed->networkRemoteAddrFilter, "-b");
    EXPECT_EQ(parsed->networkRemoteAddrRegexPattern, "--pid");

    const auto attached = parse({
        "list", "--name=--user", "--cmdline=--config", "--exec-path=--output json",
        "--remote-addr=", "--name-regex=--brief",
    });
    ASSERT_TRUE(attached);
    EXPECT_EQ(attached->name, "--user");
    EXPECT_EQ(attached->cmdlineFilter, "--config");
    EXPECT_EQ(attached->executablePathFilter, "--output json");
    EXPECT_EQ(attached->networkRemoteAddrFilter, "");
    EXPECT_EQ(attached->nameRegexPattern, "--brief");

    for (const char* dashWord : {"--brief", "--config", "-x", "-"}) {
        expectRejection({"name", dashWord}, {std::string("'") + dashWord + "'", "Use list --name TEXT"});
        expectRejection({"user", dashWord}, {std::string("'") + dashWord + "'", "Use list --user TEXT"});
    }
    expectRejection({"user", "--name=worker"}, {"'--name=worker'", "Use list --user TEXT"});
}

TEST_F(OptionValueTest, ShowAcceptsPositionalPidAndRefusesSecondPid) {
    const auto plain = parse({"show", "1234"});
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->command, "show");
    EXPECT_EQ(plain->pid, 1234);

    const auto withFlags = parse({"show", "1234", "--threads", "--network"});
    ASSERT_TRUE(withFlags);
    EXPECT_EQ(withFlags->command, "show");
    EXPECT_EQ(withFlags->pid, 1234);
    EXPECT_TRUE(withFlags->showThreads);
    EXPECT_TRUE(withFlags->showNetworkConnections);

    const auto withOption = parse({"show", "--pid", "1234"});
    ASSERT_TRUE(withOption);
    EXPECT_EQ(withOption->pid, 1234);

    const auto help = parse({"show", "1234", "--help"});
    ASSERT_TRUE(help);
    EXPECT_TRUE(help->showHelp);

    expectRejection({"show", "1234", "--pid", "5678"}, {"--pid was given more than once."});
    expectRejection({"show", "1234", "-p", "5678"}, {"--pid was given more than once."});
    expectRejection({"show", "--pid", "1234", "--pid", "5678"}, {"--pid was given more than once."});
    for (const char* bad : {"0", "-1", "abc"}) {
        expectRejection({"show", bad}, {std::string("Invalid PID '") + bad + "'"});
    }
}

TEST_F(OptionValueTest, HelpTakesThePlaceOfACommandOperand) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"help"}, {"list", "-h"}, {"show", "--help"}, {"pid", "-h"}, {"name", "--help"},
             {"user", "-h"}, {"system", "--help"}, {"top", "-h"}, {"summary", "--help"},
             {"signal", "--help"}, {"signal", "1", "--help"}, {"signal", "bad", "--help"}, {"renice", "1", "-h"},
             {"affinity", "1", "--help"}, {"name", "worker", "-h"},
             {"--help", "--bad"},
         })) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parse(args);
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(parsed->showHelp);
    }
    expectRejection({"--bad", "--help"}, {"Unknown option '--bad'"});
}

TEST_F(OptionValueTest, VersionBehavesLikeHelpAndIsDocumented) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"--version"}, {"-V"}, {"list", "-V"}, {"show", "--version"}, {"pid", "-V"},
             {"name", "--version"}, {"user", "-V"}, {"system", "--version"}, {"top", "-V"},
             {"summary", "--version"}, {"signal", "--version"}, {"signal", "1", "--version"},
             {"renice", "1", "-V"}, {"affinity", "1", "--version"}, {"name", "worker", "-V"},
             {"signal", "1", "0", "--version"},
         })) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parse(args);
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(parsed->showVersion);
        EXPECT_FALSE(parsed->showHelp);
    }
    expectRejection({"list", "--version=yes"}, {"--version does not take a value"});
    const auto text = parse({"list", "-u", "--version", "--name", "-V"});
    ASSERT_TRUE(text);
    EXPECT_FALSE(text->showVersion);
    EXPECT_EQ(text->user, "--version");
    EXPECT_EQ(text->name, "-V");

    testing::internal::CaptureStdout();
    printUsage();
    const std::string help = testing::internal::GetCapturedStdout();
    EXPECT_TRUE(help.contains("-V, --version")) << help;
}

TEST_F(OptionValueTest, RejectsUnknownNetworkProtocolAndListsValidNames) {
    expectRejection({"list", "--net-protocol", "tpc"}, {"'tpc'", "TCP UDP TCP6 UDP6"});
    const auto parsed = parse({"list", "--net-protocol=tCp6"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->networkProtocol, "TCP6");
}

TEST_F(OptionValueTest, RejectsUnknownNetworkStateAndListsValidNames) {
    expectRejection({"list", "--net-state", "LISTENING"}, {
        "'LISTENING'",
        "ESTABLISHED SYN_SENT SYN_RECV FIN_WAIT1 FIN_WAIT2 TIME_WAIT CLOSE CLOSE_WAIT LAST_ACK LISTEN CLOSING UNKNOWN UNCONN",
    });
    const auto parsed = parse({"list", "--net-state=uNcOnN"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->networkState, "UNCONN");
}

TEST_F(OptionValueTest, ResolvesAdditionalSignalNames) {
    const auto signals = std::to_array<std::pair<const char*, int>>({
        {"HUP", SIGHUP}, {"INT", SIGINT}, {"QUIT", SIGQUIT}, {"ILL", SIGILL},
        {"TRAP", SIGTRAP}, {"ABRT", SIGABRT}, {"BUS", SIGBUS}, {"FPE", SIGFPE},
        {"USR1", SIGUSR1}, {"SEGV", SIGSEGV}, {"USR2", SIGUSR2}, {"PIPE", SIGPIPE},
        {"ALRM", SIGALRM}, {"CHLD", SIGCHLD}, {"CONT", SIGCONT}, {"STOP", SIGSTOP},
        {"TSTP", SIGTSTP}, {"TTIN", SIGTTIN}, {"TTOU", SIGTTOU}, {"WINCH", SIGWINCH},
        {"URG", SIGURG}, {"SIGXCPU", SIGXCPU}, {"XFSZ", SIGXFSZ}, {"VTALRM", SIGVTALRM},
        {"PROF", SIGPROF}, {"IO", SIGIO}, {"poll", SIGIO}, {"PWR", SIGPWR}, {"SYS", SIGSYS},
#ifdef SIGSTKFLT
        {"STKFLT", SIGSTKFLT},
#endif
    });
    for (const auto& [input, expected] : signals) {
        SCOPED_TRACE(input);
        const auto parsed = parse({"signal", "1", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->signalNumber, expected);
    }
}

TEST_F(OptionValueTest, ReadsAttachedValuesForOptionalArguments) {
    const auto list = parse({"list", "--pid=1", "--local-port=443", "--field=pid"});
    ASSERT_TRUE(list);
    EXPECT_EQ(list->pid, 1);
    EXPECT_EQ(list->networkLocalPort, 443);
    EXPECT_EQ(list->singleField, "pid");

    const auto show = parse({"show", "--pid=1", "--perf=50", "--network"});
    ASSERT_TRUE(show);
    EXPECT_EQ(show->perfDurationMs, 50);
    EXPECT_TRUE(show->showNetworkConnections);

    const auto system = parse({"system", "--watch=3"});
    ASSERT_TRUE(system);
    EXPECT_EQ(system->watchIntervalSeconds, 3);

    expectRejection({"show", "--pid=1", "--network="}, {"--network does not take a value"});
    expectRejection({"show", "--pid=1", "--perf=0"}, {"--perf", "'0'"});
    expectRejection({"system", "--watch=abc"}, {"--watch", "'abc'"});
    expectRejection({"list", "--brief=yes"}, {"--brief does not take a value"});
    expectRejection({"list", "--help=yes"}, {"--help does not take a value"});
    expectRejection({"list", "-u=root"}, {"Unknown option '-u=root'"});
}

using NetworkOptionTest = OptionValueTest;

TEST_F(NetworkOptionTest, RefusesNetworkOnListingAndAcceptsLocalPort) {
    constexpr std::string_view message =
        "--network shows the sockets of one process (show, pid). To search for a local port, use --local-port.";
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"--network"}, {"list", "--network"}, {"list", "--network", "8080"},
             {"list", "--network=8080"}, {"name", "worker", "--network", "8080"},
             {"user", "sam", "--network"},
         })) {
        expectRejection(args, {message});
    }
    EXPECT_TRUE(parse({"list", "--local-port", "8080"}));
    expectRejection({"list", "--local-port"}, {"--local-port requires a port"});
}

TEST_F(NetworkOptionTest, RequiresAPortOnlyForListingCommands) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"--local-port"}, {"list", "--local-port"}, {"name", "worker", "--local-port"},
             {"user", "sam", "--local-port"},
         })) {
        expectRejection(args, {"--local-port requires a port"});
    }
    const auto parsed = parse({"pid", "42", "--network", "--threads"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->showNetworkConnections);
    EXPECT_TRUE(parsed->showThreads);
}

TEST_F(NetworkOptionTest, ReportsInvalidSeparateValuesWithTheirOptionAndRange) {
    for (const auto* port : {"0", "65536", "99999", "-1", "abc"}) {
        expectRejection({"list", "--local-port", port}, {"Invalid port", port, "--local-port", "1-65535"});
        expectRejection({"list", "--remote-port", port}, {"Invalid port", port, "--remote-port", "1-65535"});
    }
    constexpr uint16_t highestPort = 65535;
    for (const uint16_t port : {uint16_t{1}, highestPort}) {
        const auto text = std::to_string(port);
        const auto ports = parse({"list", "--local-port", text, "--remote-port", text});
        ASSERT_TRUE(ports);
        EXPECT_EQ(ports->networkLocalPort, port);
        EXPECT_EQ(ports->networkRemotePort, port);
    }
    constexpr std::string_view watchHint = "Use whole seconds from 1 to 2147483647.";
    constexpr std::string_view perfHint = "Use whole milliseconds from 1 to 2147483647.";
    for (const auto* value : {"0", "0.5", ".5", "+.5", "-.5", "2147483648"}) {
        const auto quotedValue = "'" + std::string(value) + "'";
        expectRejection({"system", "--watch", value}, {"--watch", quotedValue, watchHint});
        expectRejection({"pid", "42", "--perf", value}, {"--perf", quotedValue, perfHint});
    }
    expectRejection({"top", "--watch", "2s"}, {"--watch", "'2s'", watchHint});
    expectRejection({"pid", "42", "--perf", "500ms"}, {"--perf", "'500ms'", perfHint});
    expectRejection({"pid", "42", "--perf", "-1"}, {"--perf", "'-1'", perfHint});
    expectRejection({"top", "--watch", "99999999999999999999"}, {"--watch", watchHint});

    const auto watch = parse({"system", "--watch", "2147483647"});
    ASSERT_TRUE(watch);
    EXPECT_EQ(watch->watchIntervalSeconds, 2147483647);
    const auto perf = parse({"pid", "42", "--perf", "2147483647"});
    ASSERT_TRUE(perf);
    EXPECT_EQ(perf->perfDurationMs, 2147483647);
}

TEST_F(NetworkOptionTest, LeavesOptionsAndWordsAfterOptionalNumbers) {
    const auto parsed = parse({"top", "--watch", "--state=Z"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->watchIntervalSeconds, 2);
    EXPECT_EQ(parsed->stateFilter, 'Z');
    expectRejection({"pid", "42", "--perf", "fast"}, {"Unexpected argument 'fast'"});
}

TEST_F(OptionValueTest, MissingValueNamesFollowingOptionAndKeepsNegativeNumbers) {
    expectRejection({"list", "--pid", "--brief"}, {"Error: --pid needs a value, but '--brief' follows."});
    expectRejection({"list", "-p", "-b"}, {"Error: --pid needs a value, but '-b' follows."});
    expectRejection({"list", "--state", "--output"}, {"Error: --state needs a value, but '--output' follows."});
    expectRejection({"list", "--min-rss", "--brief"}, {"Error: --min-rss needs a value, but '--brief' follows."});
    expectRejection({"list", "--local-port", "--remote-port", "443"},
                    {"Error: --local-port needs a value, but '--remote-port' follows."});
    expectRejection({"list", "--output", "--brief"}, {"Error: --output needs a value, but '--brief' follows."});
    expectRejection({"top", "--count", "--io"}, {"Error: --count needs a value, but '--io' follows."});
    expectRejection({"list", "--columns", "--brief"}, {"Error: --columns needs a value, but '--brief' follows."});
    expectRejection({"list", "--field", "--brief"}, {"Error: --field needs a value, but '--brief' follows."});
    expectRejection({"list", "--sort-by", "--brief"}, {"Error: --sort-by needs a value, but '--brief' follows."});

    // Negative numbers remain values, not missing-value errors.
    expectRejection({"list", "--pid", "-1"}, {"Invalid PID '-1'"});
    expectRejection({"list", "--min-rss", "-1"}, {"Invalid value for --min-rss '-1'"});
    const auto negPriority = parse({"list", "--min-priority", "-10"});
    ASSERT_TRUE(negPriority);
    EXPECT_EQ(negPriority->minPriority, -10);
}

TEST_F(OptionValueTest, LimitErrorsSayWhatTheyExpect) {
    for (const std::string option : {"--min-rss", "--max-rss", "--min-vm", "--max-vm"}) {
        expectRejection({"list", option, "100MB"},
                        {option, "'100MB'", "Use whole KB, for example 102400 for 100 MiB."});
    }
    expectRejection({"top", "--count", "0"}, {"--count", "'0'", "1 or more"});
    for (const std::string option : {"--min-threads", "--max-threads"}) {
        expectRejection({"list", option, "-1"}, {option, "'-1'", "0 or more"});
    }
    for (const std::string option : {"--min-priority", "--max-priority"}) {
        expectRejection({"list", option, "high"}, {option, "'high'", "whole number"});
    }
}

TEST_F(OptionValueTest, SuggestsLongOptionsMatchingPrefix) {
    expectRejection({"list", "--sort-b"}, {"Error: Unknown option '--sort-b'. Did you mean --sort-by?"});
    expectRejection({"list", "--sort-b=pid"}, {"Unknown option '--sort-b=pid'. Did you mean --sort-by?"});
    expectRejection({"list", "--sort"}, {"Error: Unknown option '--sort'. Did you mean --sort-by or --sort-order?"});
    expectRejection({"list", "--net"},
                    {"Error: Unknown option '--net'. Did you mean --net-protocol or --net-state?"});
    expectRejection({"list", "--hel"}, {"Error: Unknown option '--hel'. Did you mean --help?"});

    for (const char* noHint : {"--netw", "--sort-yb", "--config-file", "--", "-x"}) {
        expectRejection({"list", noHint}, {std::string("Unknown option '") + noHint + "'."});
        EXPECT_FALSE(lastError().contains("Did you mean")) << lastError();
    }
}

TEST_F(OptionValueTest, SuggestsOnlyOptionsAcceptedByTheCommand) {
    const auto options = std::to_array<std::string>({
        "--help", "--version", "--pid=1", "--name=a", "--user=root", "--state=R", "--ppid=1", "--uid=0",
        "--min-rss=1", "--max-rss=2", "--min-threads=1", "--max-threads=2", "--cmdline=a", "--exec-path=a",
        "--name-regex=a", "--cmdline-regex=a", "--exec-path-regex=a", "--min-vm=1", "--max-vm=2",
        "--min-priority=1", "--max-priority=2", "--local-port=80", "--remote-port=443", "--remote-addr=a",
        "--remote-addr-regex=a", "--net-protocol=tcp", "--net-state=listen", "--sort-by=pid", "--sort-order=asc",
        "--brief", "--columns=pid", "--field=pid", "--no-truncate-cmdline", "--output=json", "--children",
        "--descendants", "--threads", "--open-files", "--network", "--env", "--environment", "--maps",
        "--limits", "--cgroup", "--affinity", "--perf", "--watch", "--count=1", "--io", "--mem",
    });
    for (const auto& command : std::to_array<std::vector<std::string>>({
             {}, {"list"}, {"name", "worker"}, {"user", "root"}, {"show", "1"}, {"pid", "1"},
             {"top"}, {"system"}, {"summary"}, {"signal", "1", "0"}, {"renice", "1", "5"},
             {"affinity", "1", "0"}, {"help"}, {"list", "-p", "1", "-u", "root", "-s", "R", "--net-state=listen"},
         })) {
        SCOPED_TRACE(testing::PrintToString(command));
        for (const auto& option : options) {
            const auto name = option.substr(0, option.find('='));
            auto args = command;
            args.push_back(name.substr(0, 3));
            const bool unknown = !parse(args); // The help command ignores all following words.
            const auto message = lastError();
            const bool suggested = message.contains(" " + name + " ") || message.contains(" " + name + "?");
            args.back() = option;
            const bool accepted = parse(args).has_value();
            EXPECT_EQ(suggested, unknown && accepted) << option << " " << message;
        }
    }
}

TEST_F(OptionValueTest, JsonOnlyCommandsSuggestJsonOutput) {
    constexpr std::string_view hint = "Omit --output for text. Use --output json for a single report without --watch.";
    expectRejection({"system", "-o", "text"}, {"-o text cannot be used with the 'system' command.", hint});
    expectRejection({"top", "-o", "csv"}, {"-o csv cannot be used with the 'top' command.", hint});
    expectRejection({"summary", "-o", "csv"}, {"-o csv cannot be used with the 'summary' command.",
                                               "Use --output json or leave --output out."});
    expectRejection({"system", "--output=table"}, {"--output table cannot be used with the 'system' command.", hint});
    expectRejection({"system", "--watch", "-o", "text"}, {"-o text", hint});
    expectRejection({"top", "-o", "csv", "--watch"}, {"-o csv", hint});
}

TEST_F(OptionValueTest, RepeatedCpuRangesYieldSortedUniqueIndices) {
    constexpr int repeats = 100;
    std::string cpus = "1023";
    for (int i = 0; i < repeats; ++i) {
        cpus += ",2-4,0-3";
    }
    const auto parsed = parse({"affinity", "1", cpus});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->affinityCpus, (std::vector<int>{0, 1, 2, 3, 4, 1023}));
    for (const std::string outside : {"1024", "0-1024", "0,-1"}) {
        expectRejection({"affinity", "1", outside}, {"Invalid CPU list '" + outside, "at most 1023"});
    }
}
