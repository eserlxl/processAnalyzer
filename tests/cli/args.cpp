// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/args.h" // Includes analyzer/process_model.h indirectly

#include <vector>
#include <string>
#include <string_view>
#include <initializer_list>
#include <array>
#include <optional>
#include <regex>
#include <span>
#include <csignal>
#include <iostream>
#include <sstream>
#include <utility>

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
    std::vector<std::string> args = {"processAnalyzer", "list", "--brief"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        EXPECT_TRUE(parsedArgs.value().briefMode);
    } else {
        FAIL() << "Expected a valid parsed argument object.";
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
    std::vector<std::string> args = {"processAnalyzer", "list", "--sort-by", "pid"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    if (parsedArgs.has_value()) {
        EXPECT_EQ(parsedArgs.value().command, "list");
        ASSERT_TRUE(parsedArgs.value().sortBy.has_value());
        EXPECT_EQ(parsedArgs.value().sortBy.value(), ProcessSortField::pid);
        EXPECT_EQ(parsedArgs.value().sortOrder, SortOrder::asc); // Default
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
    ASSERT_TRUE(parsedArgs.value().watchIntervalSeconds.has_value());
    EXPECT_EQ(parsedArgs.value().watchIntervalSeconds.value(),
              ParsedArguments::kDefaultWatchIntervalSeconds);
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

TEST_F(ArgsTestFixture, ParseTopCountRejectsNonPositive) {
    std::vector<std::string> args = {"processAnalyzer", "top", "--count", "0"};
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
    auto argv = makeArgv({"processAnalyzer", "list", "--network", "8080"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkPortFilter.has_value());
    EXPECT_EQ(*parsed->networkPortFilter, static_cast<uint16_t>(8080));
    EXPECT_FALSE(parsed->showNetworkConnections);
}

TEST_F(ArgsTestFixture, NetworkPortFilterRejectedForShowCommand) {
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--network", "8080"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsed.has_value());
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

TEST_F(ArgsTestFixture, ParseCommandLineInvalidPid) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid", "abc"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineMissingPidValue) {
    std::vector<std::string> args = {"processAnalyzer", "show", "--pid"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

class PidOptionTest : public ArgsTestFixture {};

TEST_F(PidOptionTest, RejectsPidOptionAfterPositionalPid) {
    auto argv = makeArgv({"processAnalyzer", "pid", "1234", "--pid", "5678"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
}

TEST_F(PidOptionTest, RejectsPidOptionForSignal) {
    auto argv = makeArgv({"processAnalyzer", "signal", "1234", "0", "--pid", "5678"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
}

TEST_F(PidOptionTest, RejectsPidOptionForRenice) {
    auto argv = makeArgv({"processAnalyzer", "renice", "1234", "5", "--pid", "5678"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
}

TEST_F(PidOptionTest, RejectsShortPidOptionForAffinity) {
    auto argv = makeArgv({"processAnalyzer", "affinity", "1234", "0", "-p", "5678"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv));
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
        {.args = {"summary", "--network", "8080"}, .refusedOption = "--network"},
        {.args = {"summary", "--output", "csv"}, .refusedOption = "--output csv"},
        {.args = {"system", "--field", "pid"}, .refusedOption = "--field"},
        {.args = {"system", "-o", "vertical"}, .refusedOption = "-o vertical"},
        {.args = {"top", "--sort-by", "pid"}, .refusedOption = "--sort-by"},
        {.args = {"top", "--sort-order", "desc"}, .refusedOption = "--sort-order"},
        {.args = {"top", "--network", "8080"}, .refusedOption = "--network"},
        {.args = {"show", "--pid", "1", "--name", "other"}, .refusedOption = "--name"},
        {.args = {"show", "--pid", "1", "--network", "8080"}, .refusedOption = "--network"},
        {.args = {"pid", "1", "--ppid", "2"}, .refusedOption = "--ppid"},
        {.args = {"pid", "1", "-p", "2"}, .refusedOption = "-p"},
        {.args = {"list", "--watch"}, .refusedOption = "--watch"},
        {.args = {"name", "worker", "--io"}, .refusedOption = "--io"},
        {.args = {"user", "root", "--threads"}, .refusedOption = "--threads"},
        {.args = {"signal", "1", "0", "--output", "json"}, .refusedOption = "--output"},
        {.args = {"renice", "1", "5", "-u", "root"}, .refusedOption = "-u"},
        {.args = {"affinity", "1", "0", "-b"}, .refusedOption = "-b"},
        {.args = {"list", "--network", "8080", "--sort-by", "pid"}, .refusedOption = {}},
        {.args = {"name", "worker", "--remote-port", "443", "--field", "pid"}, .refusedOption = {}},
        {.args = {"user", "root", "--net-protocol", "tcp", "-s", "S"}, .refusedOption = {}},
        {.args = {"show", "--pid", "1", "--network"}, .refusedOption = {}},
        {.args = {"pid", "1", "--columns", "pid"}, .refusedOption = {}},
        {.args = {"top", "-p", "1", "--ppid", "2", "--cmdline=--watch", "--count", "5", "--mem", "-o", "json"}, .refusedOption = {}},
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
}

TEST_F(OptionScopeTest, RejectsFiltersThatReplaceOperands) {
    for (const auto& [command, option] : std::to_array<std::pair<std::string, std::string>>({
             {"name", "--name"}, {"user", "--user"}, {"user", "-u"},
         })) {
        expectParse({command, "worker", option, "other"},
                    {option, "cannot be used with the '" + command + "' command."});
    }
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
        {.args = {"top", "--io", "--mem"}, .option = "--io", .conflict = "--mem"},
        {.args = {"list", "--output", "json", "--field", "pid"}, .option = "--field", .conflict = "--output"},
        {.args = {"list", "--field", "pid", "--output", "table"}, .option = "--field", .conflict = "--output"},
        {.args = {"pid", "1", "--field", "pid", "--columns", "pid"}, .option = "--field", .conflict = "--columns"},
        {.args = {"list", "--columns", "pid", "--output", "vertical"}, .option = "--columns", .conflict = "--output vertical"},
        {.args = {"list", "--output", "tree", "--columns", "rss"}, .option = "--columns", .conflict = "--output tree"},
        {.args = {"show", "--pid", "1", "--threads", "--output", "json"}, .option = "--threads", .conflict = "--output json"},
        {.args = {"show", "--pid", "1", "--output", "table", "--children"}, .option = "--children", .conflict = "--output table"},
        {.args = {"show", "--pid", "1", "--perf", "100", "-o", "csv"}, .option = "--perf", .conflict = "--output csv"},
        {.args = {"pid", "1", "--output", "ndjson", "--environment"}, .option = "--environment", .conflict = "--output ndjson"},
        {.args = {"pid", "1", "--network", "--output", "tree"}, .option = "--network", .conflict = "--output tree"},
        {.args = {"pid", "1", "--open-files", "--columns", "pid"}, .option = "--open-files", .conflict = "--columns"},
        {.args = {"pid", "1", "--field", "pid", "--maps"}, .option = "--maps", .conflict = "--field"},
        {.args = {"list", "--columns", "pid,pid"}, .option = "--columns", .conflict = "Duplicate column 'pid'"},
        {.args = {"list", "--columns", "PID,name, pid ", "--output", "json"}, .option = "--columns", .conflict = "Duplicate column 'pid'"},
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
        {"show", "--pid", "1"},
        {"system"},
        {"--help"},
        {"list", "--user", "www-data", "--sort-by", "rss", "--sort-order", "desc"},
        {"show", "--pid", "1", "--children", "--open-files"},
        {"system", "--watch", "1"},
        {"top"},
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
        {"list", "--pid", "1"},
        {"list", "--ppid", "1"},
        {"list", "--name", "nginx"},
        {"list", "--user", "root"},
        {"list", "--uid", "1000"},
        {"list", "--state", "Z"},
        {"list", "--cmdline", "worker"},
        {"list", "--exec-path", "/usr/bin"},
        {"list", "--name-regex", "^(fire|chrom)"},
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
        {"list", "--network", "8080"},
        {"list", "--remote-port", "443"},
        {"list", "--remote-addr", "10.0.0"},
        {"list", "--remote-addr-regex", R"(^192\.168\.)"},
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

    for (const auto& args : examples) {
        expectParse(args);
    }
}

TEST_F(ArgsTestFixture, ParseCommandLineInvalidSortBy) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--sort-by", "invalid"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineInvalidSortOrder) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--sort-by", "pid", "--sort-order", "invalid"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineInvalidState) {
    std::vector<std::string> args = {"processAnalyzer", "list", "--state", "RUNNING"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLineUnknownCommand) {
    std::vector<std::string> args = {"processAnalyzer", "unknown_command"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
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

TEST_F(ArgsTestFixture, ParseCommandLinePositionalPidCommandMissingValue) {
    std::vector<std::string> args = {"processAnalyzer", "pid"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseCommandLinePositionalPidCommandInvalidValue) {
    std::vector<std::string> args = {"processAnalyzer", "pid", "not-a-number"};
    std::vector<char*> argv = makeArgv(args);
    std::optional<ParsedArguments> parsedArgs = parseCommandLine(static_cast<int>(argv.size()), argv);

    ASSERT_FALSE(parsedArgs.has_value());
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

TEST_F(ArgsTestFixture, SortByUnknownFieldReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--sort-by", "not-a-field"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_FALSE(parsed.has_value());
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

TEST_F(ArgsTestFixture, MinRssInvalidValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-rss", "notanumber"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_FALSE(parsed.has_value());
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

TEST_F(ArgsTestFixture, MinRssMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-rss"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MaxRssMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--max-rss"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MinThreadsMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-threads"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MaxThreadsMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--max-threads"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MaxRssInvalidValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--max-rss", "notanumber"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, MinThreadsInvalidValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--min-threads", "notanumber"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, UidFilterIsSet) {
    constexpr uint32_t kTestUid = 1000;
    auto argv = makeArgv({"processAnalyzer", "list", "--uid", "1000"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->uidFilter.has_value());
    EXPECT_EQ(parsed->uidFilter.value(), kTestUid);
}

TEST_F(ArgsTestFixture, UidFilterMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--uid"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, UidFilterInvalidValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--uid", "notanumber"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, UidFilterNegativeValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--uid", "-1"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, CmdlineFilterIsSet) {
    auto argv = makeArgv({"processAnalyzer", "list", "--cmdline", "--config"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->cmdlineFilter.has_value());
    EXPECT_EQ(parsed->cmdlineFilter.value(), "--config");
}

TEST_F(ArgsTestFixture, CmdlineFilterMissingValueReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--cmdline"});
    ASSERT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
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
    auto argv = makeArgv({"processAnalyzer", "show", "--pid", "1", "--env"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->showEnv);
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

TEST_F(ArgsTestFixture, ParseNameRegexInvalidPatternReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--name-regex", "["});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST(CompileFilterRegexTest, AnchorsInLookaheadsSeeTheWholeText) {
    const std::string text = "forked worker";
    for (const std::string pattern : {
             "(?=^worker)worker", "(?!^)worker", R"(k(?=\B))", R"(k(?=\b))",
             "[^f]+(?=^worker)", "work(?=er$)", "work(?!er)",
         }) {
        SCOPED_TRACE(pattern);
        const auto regex = compileFilterRegex(pattern);
        ASSERT_TRUE(regex.has_value());
        EXPECT_EQ(std::regex_search(text, *regex), std::regex_search(text, std::regex(pattern)));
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

TEST_F(ArgsTestFixture, ParseExecPathRegexInvalidPatternReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--exec-path-regex", "("});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ParseRemotePort) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-port", "443"});
    auto parsed = parseCommandLine(static_cast<int>(argv.size()), argv);
    ASSERT_TRUE(parsed.has_value());
    ASSERT_TRUE(parsed->networkRemotePort.has_value());
    EXPECT_EQ(parsed->networkRemotePort.value(), 443);
}

TEST_F(ArgsTestFixture, ParseRemotePortRejectsOutOfRange) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-port", "70000"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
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

TEST_F(ArgsTestFixture, ParseRemoteAddrRegexInvalidPatternReturnsNullopt) {
    auto argv = makeArgv({"processAnalyzer", "list", "--remote-addr-regex", "("});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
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

    // The --help output must advertise every format the parser accepts, including
    // ndjson and tree, so the help text stays in sync with parseCommandLine.
    EXPECT_NE(out.find("ndjson"), std::string::npos);
    EXPECT_NE(out.find("tree"), std::string::npos);
}

TEST(PrintUsageTest, DistinguishesInspectionOptionsFromConnectionFilters) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    const auto start = out.find("Inspection options");
    ASSERT_NE(start, std::string::npos);
    const auto inspection = out.substr(start, out.find("\n\n", start) - start);
    for (const auto* option : {"show", "pid", "--children", "--perf [ms]", "--network"}) {
        EXPECT_TRUE(inspection.contains(option)) << option;
    }
    EXPECT_FALSE(inspection.contains("--network <port>"));
    const auto filters = out.find("Connection filters for list, name and user");
    ASSERT_NE(filters, std::string::npos);
    EXPECT_NE(out.find("--network <port>", filters), std::string::npos);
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
TEST(PrintUsageTest, DocumentsFieldOption) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("--field"), std::string::npos);
    EXPECT_TRUE(out.contains("line breaks"));
    EXPECT_TRUE(out.contains("--output ndjson"));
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

TEST(HasStaticProcessFilterTest, TrueForNameRegexPattern) {
    // Regression: top --name-regex populates filter.nameRegex but was never applied
    // because the gate omitted nameRegexPattern.
    ParsedArguments args;
    args.command = "top";
    args.nameRegexPattern = "foo.*";
    EXPECT_TRUE(hasStaticProcessFilter(args));
}

TEST(HasStaticProcessFilterTest, TrueForCmdlineRegexPattern) {
    // Regression: top --cmdline-regex was likewise silently ignored.
    ParsedArguments args;
    args.command = "top";
    args.cmdlineRegexPattern = "bar";
    EXPECT_TRUE(hasStaticProcessFilter(args));
}

TEST(HasStaticProcessFilterTest, TrueForEachStaticCriterion) {
    { ParsedArguments a; a.pid = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.name = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.nameRegexPattern = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.cmdlineFilter = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.cmdlineRegexPattern = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.executablePathFilter = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.executablePathRegexPattern = "x"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.user = "root"; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.stateFilter = 'R'; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.uidFilter = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.ppidFilter = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.minRssKb = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.maxRssKb = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.minVmKb = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.maxVmKb = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.minThreads = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.maxThreads = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.minPriority = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
    { ParsedArguments a; a.maxPriority = 1; EXPECT_TRUE(hasStaticProcessFilter(a)); }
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

TEST_F(ArgsTestFixture, ParseSignalCommandRejectsInvalidSignal) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "NOPE"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseSignalCommandRejectsOutOfRangeNumber) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234", "999"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseSignalCommandRequiresSignal) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "1234"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseSignalCommandRejectsMissingPid) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseSignalCommandRejectsInvalidPid) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "signal", "notapid", "TERM"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, PrintUsageMentionsSignalCommand) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();
    EXPECT_NE(out.find("signal"), std::string::npos);
}

TEST_F(ArgsTestFixture, ParseReniceCommandWithPositiveNice) {
    constexpr int kNice = 10;
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234", "10"});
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

TEST_F(ArgsTestFixture, ParseReniceCommandRejectsOutOfRangeNice) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234", "20"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseReniceCommandRejectsMissingNice) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseReniceCommandRejectsInvalidNice) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice", "1234", "lots"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseReniceCommandRejectsMultipleLeadingSigns) {
    auto argv = makeArgv({"processAnalyzer", "renice", "1234", "+-5"});
    EXPECT_FALSE(parseCommandLine(static_cast<int>(argv.size()), argv).has_value());
}

TEST_F(ArgsTestFixture, ParseReniceCommandRejectsMissingPid) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "renice"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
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

TEST_F(ArgsTestFixture, ParseAffinityCommandRejectsReversedRange) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity", "1234", "3-1"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseAffinityCommandRejectsInvalidToken) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity", "1234", "0,x"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseAffinityCommandRejectsMissingList) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity", "1234"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
}

TEST_F(ArgsTestFixture, ParseAffinityCommandRejectsMissingPid) {
    std::vector<char*> argv = makeArgv({"processAnalyzer", "affinity"});
    std::optional<ParsedArguments> parsedArgs =
        parseCommandLine(static_cast<int>(argv.size()), argv);
    EXPECT_FALSE(parsedArgs.has_value());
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
        args.insert(args.begin(), "processAnalyzer");
        const auto argv = makeArgv(args);
        return parseCommandLine(static_cast<int>(argv.size()), argv);
    }

    void expectRejection(const std::vector<std::string>& args,
                         std::initializer_list<std::string_view> diagnostics) {
        SCOPED_TRACE(testing::PrintToString(args));
        error.str("");
        EXPECT_FALSE(parse(args));
        const auto message = error.str();
        for (const auto diagnostic : diagnostics) {
            EXPECT_TRUE(message.contains(diagnostic)) << message;
        }
    }

private:
    std::ostringstream error;
    std::streambuf* originalError = nullptr;
};

TEST_F(OptionValueTest, SortKeysAreColumns) {
    testing::internal::CaptureStdout();
    printUsage();
    const auto help = testing::internal::GetCapturedStdout();
    const auto start = help.find("--columns");
    ASSERT_NE(start, std::string::npos);
    const auto columnsHelp = help.substr(start, help.find("\n  --", start) - start);

    for (const char* key : {
             "pid", "ppid", "uid", "user", "name", "state", "rss", "vm", "threads", "start-time",
             "cmdline", "exec-path", "cwd", "cpu-time", "cpu-user-time", "cpu-kernel-time",
             "io-read", "io-write", "priority",
         }) {
        SCOPED_TRACE(key);
        const auto columns = parse({"list", "--sort-by", key, "--columns", key});
        ASSERT_TRUE(columns);
        EXPECT_TRUE(columns->sortBy);
        EXPECT_EQ(columns->selectedColumns, std::vector<std::string>{key});
        const auto field = parse({"list", "--field", key});
        ASSERT_TRUE(field);
        EXPECT_EQ(field->singleField, key);
        EXPECT_TRUE(columnsHelp.contains(key));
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

TEST_F(OptionValueTest, RecognizedOptionsRequireAnExplicitTextValue) {
    expectRejection({"list", "--name", "--user", "root"}, {"'--user'", "--name=VALUE"});
    expectRejection({"list", "--name", "--brief"}, {"'--brief'", "--name=VALUE"});
    expectRejection({"list", "--name", "--user=root"}, {"'--user=root'", "--name=VALUE"});
    expectRejection({"list", "--cmdline-regex", "-o"}, {"'-o'", "--cmdline-regex=VALUE"});
    expectRejection({"list", "-u", "--help"}, {"'--help'", "--user=VALUE"});
    expectRejection({"name", "--brief"}, {"'--brief'", "list --name=VALUE"});
    expectRejection({"user", "--name=worker"}, {"'--name=worker'", "list --user=VALUE"});

    const auto literal = parse({
        "list", "--name=--user", "--cmdline", "--config", "--exec-path", "--output json",
        "--remote-addr=", "--name-regex=--brief",
    });
    ASSERT_TRUE(literal);
    EXPECT_EQ(literal->name, "--user");
    EXPECT_EQ(literal->cmdlineFilter, "--config");
    EXPECT_EQ(literal->executablePathFilter, "--output json");
    EXPECT_EQ(literal->networkRemoteAddrFilter, "");
    EXPECT_EQ(literal->nameRegexPattern, "--brief");
}

TEST_F(OptionValueTest, HelpTakesThePlaceOfACommandOperand) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"list", "-h"}, {"show", "--help"}, {"pid", "-h"}, {"name", "--help"},
             {"user", "-h"}, {"system", "--help"}, {"top", "-h"}, {"summary", "--help"},
             {"signal", "--help"}, {"signal", "1", "--help"}, {"renice", "1", "-h"},
             {"affinity", "1", "--help"}, {"name", "worker", "-h"},
         })) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parse(args);
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(parsed->showHelp);
    }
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
    const auto list = parse({"list", "--pid=1", "--network=443", "--field=pid"});
    ASSERT_TRUE(list);
    EXPECT_EQ(list->pid, 1);
    EXPECT_EQ(list->networkPortFilter, 443);
    EXPECT_EQ(list->singleField, "pid");

    const auto show = parse({"show", "--pid=1", "--perf=50", "--network"});
    ASSERT_TRUE(show);
    EXPECT_EQ(show->perfDurationMs, 50);
    EXPECT_TRUE(show->showNetworkConnections);

    const auto system = parse({"system", "--watch=3"});
    ASSERT_TRUE(system);
    EXPECT_EQ(system->watchIntervalSeconds, 3);

    expectRejection({"show", "--pid=1", "--network="}, {"Invalid port", "--network"});
    expectRejection({"show", "--pid=1", "--perf=0"}, {"--perf", "'0'"});
    expectRejection({"system", "--watch=abc"}, {"--watch", "'abc'"});
    expectRejection({"list", "--brief=yes"}, {"--brief does not take a value"});
    expectRejection({"list", "--help=yes"}, {"--help does not take a value"});
    expectRejection({"list", "-u=root"}, {"Unknown option '-u=root'"});
}

using NetworkOptionTest = OptionValueTest;

TEST_F(NetworkOptionTest, RequiresAPortOnlyForListingCommands) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"--network"}, {"list", "--network"}, {"name", "worker", "--network"},
             {"user", "sam", "--network", "--brief"},
         })) {
        expectRejection(args, {"--network requires a port"});
    }
    const auto parsed = parse({"pid", "42", "--network", "--threads"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->showNetworkConnections);
    EXPECT_TRUE(parsed->showThreads);
}

TEST_F(NetworkOptionTest, ReportsInvalidSeparateValuesWithTheirOptionAndRange) {
    for (const auto* port : {"65536", "-1", "abc"}) {
        expectRejection({"list", "--network", port}, {"Invalid port", port, "--network", "1-65535"});
    }
    constexpr std::string_view intervalRange = "Use a positive integer up to 2147483647.";
    for (const auto* value : {"0", "2147483648"}) {
        const auto quotedValue = "'" + std::string(value) + "'";
        expectRejection({"system", "--watch", value}, {"--watch", quotedValue, intervalRange});
        expectRejection({"pid", "42", "--perf", value}, {"--perf", quotedValue, intervalRange});
    }
    expectRejection({"pid", "42", "--perf", "-1"}, {"--perf", "'-1'", intervalRange});
    expectRejection({"top", "--watch", "99999999999999999999"}, {"--watch", intervalRange});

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
    EXPECT_EQ(parsed->watchIntervalSeconds, ParsedArguments::kDefaultWatchIntervalSeconds);
    EXPECT_EQ(parsed->stateFilter, 'Z');
    expectRejection({"pid", "42", "--perf", "fast"}, {"Unexpected argument 'fast'"});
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
