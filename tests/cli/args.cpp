// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/args.h"
#include "cli/command_test.h"
#include "cli/output.h"
#include "utils/string.h"

#include <algorithm>
#include <array>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <format>
#include <initializer_list>
#include <iostream>
#include <iterator>
#include <map>
#include <optional>
#include <ranges>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace process_analyzer;

TEST(ArgsTest, ParseCommandLineBasic) {
    const auto parsed = parseCommand({"list"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    EXPECT_FALSE(parsed->pid);
    EXPECT_FALSE(parsed->name);
    EXPECT_FALSE(parsed->user);
    EXPECT_FALSE(parsed->briefMode);
    EXPECT_EQ(parsed->sortOrder, SortOrder::asc);
    EXPECT_TRUE(parsed->selectedColumns.empty());
}

TEST(ArgsTest, ParseCommandLineWithPid) {
    for (const char* option : {"--pid", "-p"}) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"show", option, "1234"});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->command, "show");
        ASSERT_TRUE(parsed->pid);
        EXPECT_EQ(*parsed->pid, 1234);

        const auto list = parseCommand({"top", option, "270,+241,0270,2147483647"});
        ASSERT_TRUE(list);
        EXPECT_FALSE(list->pid);
        EXPECT_EQ(list->pids, (std::set<int>{241, 270, 2147483647}));
        EXPECT_TRUE(hasStaticProcessFilter(*list));
    }
    for (const char* value : {" +241 ", "241,0241"}) {
        const auto single = parseCommand({"list", "--pid", value});
        ASSERT_TRUE(single);
        EXPECT_EQ(single->pid, 241);
        EXPECT_TRUE(single->pids.empty());
    }
}

TEST(ArgsTest, ParseCommandLineWithName) {
    const auto parsed = parseCommand({"list", "--name", "firefox"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_TRUE(parsed->name);
    EXPECT_EQ(*parsed->name, "firefox");
}

TEST(ArgsTest, ParseCommandLineWithUser) {
    const auto parsed = parseCommand({"list", "--user", "root"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_TRUE(parsed->user);
    EXPECT_EQ(*parsed->user, "root");
}

TEST(ArgsTest, ParseCommandLineWithBrief) {
    for (const char* option : {"--brief", "-b"}) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"list", option});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->command, "list");
        EXPECT_TRUE(parsed->briefMode);
    }
}

TEST(ArgsTest, ParseCommandLineWithColumns) {
    const auto parsed = parseCommand({"list", "--columns", "pid,name"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_EQ(parsed->selectedColumns.size(), 2);
    EXPECT_EQ(parsed->selectedColumns[0], "pid");
    EXPECT_EQ(parsed->selectedColumns[1], "name");
}

TEST(ArgsTest, ParseCommandLineWithNoTruncateCmdline) {
    const auto parsed = parseCommand({"list", "--no-truncate-cmdline"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    EXPECT_TRUE(parsed->noTruncateCmdline);
}

TEST(ArgsTest, ParseCommandLineWithOutput) {
    for (const char* command : {"list", "top", "system"}) {
        SCOPED_TRACE(command);
        const auto parsed = parseCommand({command, "--output", "json"});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->command, command);
        ASSERT_TRUE(parsed->outputFormat);
        EXPECT_EQ(*parsed->outputFormat, "json");
    }
}

TEST(ArgsTest, ParseCommandLineWithVerticalOutput) {
    const auto parsed = parseCommand({"show", "--pid", "1234", "--output", "vertical"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "show");
    ASSERT_TRUE(parsed->outputFormat);
    EXPECT_EQ(*parsed->outputFormat, "vertical");
}

TEST(ArgsTest, ParseCommandLineWithStateFilter) {
    const auto parsed = parseCommand({"list", "--state", "R"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_TRUE(parsed->stateFilter);
    EXPECT_EQ(*parsed->stateFilter, 'R');
    EXPECT_TRUE(parsed->states.empty());

    const auto list = parseCommand({"top", "-s", "d,R,D,T,t"});
    ASSERT_TRUE(list);
    EXPECT_FALSE(list->stateFilter);
    EXPECT_EQ(list->states, (std::set<char>{'D', 'R', 'T', 't'}));
    EXPECT_TRUE(hasStaticProcessFilter(*list));

    const auto single = parseCommand({"list", "--state=r,R"});
    ASSERT_TRUE(single);
    EXPECT_EQ(single->stateFilter, 'R');
    EXPECT_TRUE(single->states.empty());
}

TEST(ArgsTest, ParseCommandLineWithHelp) {
    const auto parsed = parseCommand({"--help"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->showHelp);
}

TEST(ArgsTest, ParseShowFlags) {
    struct Case {
        const char* option;
        const char* pid;
        bool ParsedArguments::*flag;
    };
    const auto cases = std::to_array<Case>({
        {.option = "--ancestors", .pid = "123", .flag = &ParsedArguments::showAncestors},
        {.option = "--children", .pid = "123", .flag = &ParsedArguments::showChildren},
        {.option = "--open-files", .pid = "123", .flag = &ParsedArguments::showOpenFiles},
        {.option = "--threads", .pid = "123", .flag = &ParsedArguments::showThreads},
        {.option = "--network", .pid = "123", .flag = &ParsedArguments::showNetworkConnections},
        {.option = "--maps", .pid = "1", .flag = &ParsedArguments::showMemoryMaps},
        {.option = "--limits", .pid = "1", .flag = &ParsedArguments::showLimits},
        {.option = "--cgroup", .pid = "1", .flag = &ParsedArguments::showCgroupInfo},
        {.option = "--descendants", .pid = "1", .flag = &ParsedArguments::showDescendants},
        {.option = "--affinity", .pid = "1", .flag = &ParsedArguments::showAffinity},
    });
    for (const auto& [option, pid, flag] : cases) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"show", "--pid", pid, option});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->command, "show");
        EXPECT_TRUE((*parsed).*flag);
    }
}

TEST(ArgsTest, ParseSystemWatchWithInterval) {
    const auto parsed = parseCommand({"system", "--watch", "5"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "system");
    ASSERT_TRUE(parsed->watchIntervalSeconds);
    EXPECT_EQ(*parsed->watchIntervalSeconds, 5);
}

TEST(ArgsTest, ParseSystemWatchDefaultsInterval) {
    const auto parsed = parseCommand({"system", "--watch"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->watchIntervalSeconds, 2);
}

TEST(ArgsTest, ParseTopWithCount) {
    const auto parsed = parseCommand({"top", "--count", "5"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "top");
    ASSERT_TRUE(parsed->topCount);
    EXPECT_EQ(*parsed->topCount, 5);
    EXPECT_FALSE(parsed->topByIo);
}

TEST(ArgsTest, ParseTopByIo) {
    const auto parsed = parseCommand({"top", "--io"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->topByIo);
}

TEST(ArgsTest, ParseTopByMem) {
    const auto parsed = parseCommand({"top", "--mem"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->topByMem);
    EXPECT_FALSE(parsed->topByIo);
}

TEST(ArgsTest, ParseTopIoAndMemMutuallyExclusive) {
    EXPECT_FALSE(parseCommand({"top", "--io", "--mem"}));
}

TEST(ArgsTest, ParseTopWatchAccepted) {
    const auto parsed = parseCommand({"top", "--watch", "2"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "top");
    ASSERT_TRUE(parsed->watchIntervalSeconds);
    EXPECT_EQ(*parsed->watchIntervalSeconds, 2);
}

TEST(ArgsTest, NetworkPortFilterForList) {
    const auto parsed = parseCommand({"list", "--local-port", "8080"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->networkLocalPort);
    EXPECT_EQ(*parsed->networkLocalPort, static_cast<uint16_t>(8080));
    EXPECT_FALSE(parsed->showNetworkConnections);
}

TEST(ArgsTest, NetworkPortFilterRejectedForShowCommand) {
    EXPECT_FALSE(parseCommand({"show", "--pid", "1", "--network", "8080"}));
}

TEST(ArgsTest, ParseSubtreeWithOtherPids) {
    const auto parsed = parseCommand({"top", "--subtree", " +0100 "});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->subtreePid, 100);
    EXPECT_TRUE(hasStaticProcessFilter(*parsed));

    const auto list = parseCommand({"list", "--pid", "1,2", "--subtree=2147483647", "--ppid", "0"});
    ASSERT_TRUE(list);
    EXPECT_EQ(list->subtreePid, 2147483647);
    EXPECT_EQ(list->pids, (std::set<int>{1, 2}));
    EXPECT_EQ(list->ppidFilter, 0);
}

TEST(ArgsTest, ParseCommandLineWithPpidFilter) {
    const auto parsed = parseCommand({"list", "--ppid", "5678"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_TRUE(parsed->ppidFilter);
    EXPECT_EQ(*parsed->ppidFilter, 5678);
}

TEST(ArgsTest, ParseCommandLineRejectsConfigFile) {
    ASSERT_FALSE(parseCommand({"list", "--config-file", "/etc/processAnalyzer.conf"}));
}

TEST(PidOptionTest, RejectsNonPositivePids) {
    for (const char* pid : {"0", "-1"}) {
        SCOPED_TRACE(pid);
        for (const auto& args : std::vector<std::vector<std::string>>{
                 {"show", "--pid", pid},
                 {"list", "-p", pid},
                 {"pid", pid},
                 {"signal", pid, "0"},
                 {"renice", pid, "5"},
                 {"affinity", pid, "0"},
             }) {
            SCOPED_TRACE(args.front());
            EXPECT_FALSE(parseCommand(args));
        }
    }
}

class OptionScopeTest : public testing::Test {
protected:
    static constexpr auto connectionFilters = std::to_array<std::pair<const char*, const char*>>({
        {"--local-port", "8080"}, {"--remote-port", "443"},
        {"--local-addr", "127.0"}, {"--local-addr-regex", "^::$"}, {"--remote-addr", "10.0.0.1"},
        {"--remote-addr-regex", R"(^10\.)"}, {"--net-protocol", "tcp"}, {"--net-state", "listen"},
    });

    static void expectParse(std::vector<std::string> args,
                            std::initializer_list<std::string_view> diagnostics = {}) {
        SCOPED_TRACE(testing::PrintToString(args));
        testing::internal::CaptureStderr();
        const auto parsed = parseCommand(std::move(args));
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
    const auto commands = std::to_array<std::vector<std::string>>({
        {"list"}, {"name", "worker"}, {"user", "root"}, {"show"}, {"pid", "1"}, {"top"}, {"system"}, {"summary"},
        {"signal", "1", "0"}, {"renice", "1", "5"}, {"affinity", "1", "0"},
    });
    const auto check = [&](std::initializer_list<std::string_view> allowed,
                           std::initializer_list<std::vector<std::string>> options) {
        for (const auto& command : commands) {
            const auto& name = command.front();
            for (const auto& option : options) {
                const auto& flag = option.front();
                const bool pidOption = flag == "--pid" || flag == "-p";
                auto args = command;
                if (name == "show" && !pidOption) args.insert(args.end(), {"--pid", "1"});
                args.insert(args.end(), option.begin(), option.end());
                if (std::ranges::contains(allowed, name)) {
                    expectParse(args);
                } else if ((name == "pid" && pidOption) || (name == "name" && flag == "--name") ||
                           (name == "user" && (flag == "--user" || flag == "-u"))) {
                    expectParse(args, {"--" + name + " was given more than once."});
                } else if (flag == "--network" && (name == "list" || name == "name" || name == "user")) {
                    expectParse(args, {"--network", "--local-port"});
                } else {
                    expectParse(args, {std::format("{} cannot be used with the '{}' command.", flag, name)});
                }
            }
        }
    };
    check({"list", "name", "user", "show", "pid", "top", "system", "summary", "signal", "renice", "affinity"},
          {{"--help"}, {"-h"}, {"--version"}, {"-V"}});
    check({"list", "name", "user", "top"}, {{"--count", "1"}});
    check({"top"}, {{"--io"}, {"--mem"}});
    check({"system", "top"}, {{"--sample", "1"}});
    check({"system", "top", "summary"}, {{"--watch"}, {"--iterations", "1", "--watch"}});
    check({"show", "list", "name", "user", "top", "summary"}, {{"--pid", "2"}, {"-p", "2"}});
    check({"list", "name", "user"}, {{"--sort-by", "pid"}, {"--sort-order", "desc"}, {"--brief"}, {"-b"}});
    for (const auto& [option, value] : connectionFilters) {
        check({"list", "name", "user", "top", "summary"}, {{option, value}});
    }
    check({"list", "name", "user", "show", "pid", "top"}, {{"--columns", "name,rss"}, {"--no-truncate-cmdline"}});
    check({"list", "name", "user", "show", "pid", "top", "system", "summary"},
          {{"--output", "json"}, {"-o", "json"}, {"-o", "ndjson"}});
    check({"list", "name", "user", "show", "pid"}, {{"--field", "pid"}});
    check({"show", "pid"}, {
        {"--ancestors"}, {"--children"}, {"--descendants"}, {"--open-files"}, {"--threads"}, {"--network"}, {"--env"},
        {"--environment"}, {"--maps"}, {"--limits"}, {"--cgroup"}, {"--affinity"}, {"--perf"},
    });
    check({"list", "user", "top", "summary"}, {{"--name", "other"}});
    check({"list", "name", "top", "summary"}, {{"--user", "other"}, {"-u", "other"}});
    check({"list", "name", "user", "top", "summary"}, {
        {"--state", "R"}, {"-s", "R"}, {"--subtree", "1"}, {"--ppid", "1"}, {"--uid", "0"},
        {"--min-rss", "1"}, {"--max-rss", "2"}, {"--min-vm", "1"}, {"--max-vm", "2"},
        {"--min-threads", "1"}, {"--max-threads", "2"}, {"--min-priority", "1"}, {"--max-priority", "2"},
        {"--cwd", "a"}, {"--cwd-regex", "a"},
        {"--open-file", "a"}, {"--open-file-regex", "a"},
        {"--cmdline", "a"}, {"--exec-path", "a"}, {"--name-regex", "a"}, {"--cmdline-regex", "a"}, {"--exec-path-regex", "a"},
    });

    expectParse({"summary", "--output", "csv"}, {"--output csv", "'summary' command"});
    expectParse({"system", "-o", "vertical"}, {"-o vertical", "'system' command"});
    expectParse({"list", "--local-port", "8080", "--sort-by", "pid"});
    expectParse({"name", "worker", "--remote-port", "443", "--field", "pid"});
    expectParse({"user", "root", "--net-protocol", "tcp", "-s", "S"});
    expectParse({"top", "-p", "1", "--ppid", "2", "--cmdline=--watch", "--count", "5", "--mem", "-o", "json"});
    expectParse({"top", "--columns", "user,cmdline", "--no-truncate-cmdline", "--watch"});
    expectParse({"top", "--columns", "user,cmdline", "-o", "json"});
    expectParse({"summary", "-p", "1", "--name", "a", "-u", "root", "--state", "S", "--max-vm", "5"});
    expectParse({"summary", "--pid", "1", "--user", "root"});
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
        {.first = "--subtree", .second = "--subtree", .value = "1", .canonical = "--subtree"},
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
        {.first = "--cwd", .second = "--cwd", .value = "a", .canonical = "--cwd"},
        {.first = "--cwd-regex", .second = "--cwd-regex", .value = "a", .canonical = "--cwd-regex"},
        {.first = "--open-file", .second = "--open-file", .value = "a", .canonical = "--open-file"},
        {.first = "--open-file-regex", .second = "--open-file-regex", .value = "a", .canonical = "--open-file-regex"},
        {.first = "--min-vm", .second = "--min-vm", .value = "10", .canonical = "--min-vm"},
        {.first = "--max-vm", .second = "--max-vm", .value = "20", .canonical = "--max-vm"},
        {.first = "--min-priority", .second = "--min-priority", .value = "0", .canonical = "--min-priority"},
        {.first = "--max-priority", .second = "--max-priority", .value = "19", .canonical = "--max-priority"},
    });
    for (const auto& [first, second, value, canonical] : cases) {
        expectParse({"list", first, value, second, value}, {canonical + " was given more than once."});
    }
    for (const auto& [option, value] : connectionFilters) {
        for (const auto* command : {"list", "top", "summary"}) {
            expectParse({command, option, value, option, value}, {std::string(option) + " was given more than once."});
        }
    }
    expectParse({"show", "--pid", "1", "-p", "2"}, {"--pid was given more than once."});
    expectParse({"show", "1", "-p", "bad"}, {"--pid was given more than once."});
    expectParse({"list", "-p", "1", "--pid"}, {"--pid was given more than once."});
    expectParse({"top", "--pid=1,2", "-p", "3"}, {"--pid was given more than once."});

    // Non-filter options keep the last value.
    const auto list = parseCommand({
        "list",
        "--sort-by", "pid", "--sort-by", "rss",
        "--sort-order", "asc", "--sort-order", "desc",
        "--columns", "pid", "--columns", "name",
        "-o", "csv", "--output", "json",
        "--brief", "-b", "--no-truncate-cmdline", "--no-truncate-cmdline",
    });
    ASSERT_TRUE(list);
    EXPECT_EQ(list->sortBy, ProcessSortField::rss);
    EXPECT_EQ(list->sortOrder, SortOrder::desc);
    EXPECT_EQ(list->selectedColumns, std::vector<std::string>{"name"});
    EXPECT_EQ(list->outputFormat, "json");

    const auto ascending = parseCommand({"list", "--sort-order", "desc", "--sort-order", "asc"});
    ASSERT_TRUE(ascending);
    EXPECT_EQ(ascending->sortOrder, SortOrder::asc);

    for (const std::string command : {"summary", "top", "system"}) {
        SCOPED_TRACE(command);
        for (const auto* format : {"table", "csv", "ndjson", "vertical", "tree"}) {
            const auto parsed = parseCommand({command, "-o", format, "--output=JSON"});
            EXPECT_TRUE(parsed && parsed->outputFormat == "json") << format;
        }
        const auto ndjson = parseCommand({command, "-o", "csv", "--output=NDJSON"});
        EXPECT_TRUE(ndjson && ndjson->outputFormat == "ndjson");
        expectParse({command, "-o", "json", "--watch", "--output=ndjson"});
        expectParse({command, "-o", "ndjson", "--watch", "-o", "json"},
                    {"--watch cannot be combined with --output json", "Use --output ndjson"});
        const auto error = " cannot be used with the '" + command + "' command.";
        expectParse({command, "--output=json", "-o", "CSV"}, {"-o CSV" + error});
        expectParse({command, "-o", "table", "--help"}, {"-o table" + error});
        expectParse({command, "-o", "text", "--output=json"}, {"-o text" + error});
        expectParse({command, "-o", "table", "--output=xml", "-o", "json"}, {"--output xml" + error});
    }

    const auto field = parseCommand({"list", "--field", "pid", "--field", "name"});
    ASSERT_TRUE(field);
    EXPECT_EQ(field->singleField, "name");

    const auto top = parseCommand({"top", "--count", "5", "--count", "10", "--watch", "1", "--watch", "3",
                                   "--sample", "1", "--sample=4000", "--iterations", "1", "--iterations=4"});
    ASSERT_TRUE(top);
    EXPECT_EQ(top->topCount, 10);
    EXPECT_EQ(top->watchIntervalSeconds, 3);
    EXPECT_EQ(top->sampleDurationMs, 4000);
    EXPECT_EQ(top->iterations, 4);

    const auto watchReset = parseCommand({"top", "--watch", "45", "--watch"});
    ASSERT_TRUE(watchReset);
    EXPECT_EQ(watchReset->watchIntervalSeconds, 2);
    EXPECT_FALSE(watchReset->iterations);

    const auto show = parseCommand(
        {"show", "--pid", "1", "--network", "--network", "--perf", "100", "--perf", "300"});
    ASSERT_TRUE(show);
    EXPECT_TRUE(show->showNetworkConnections);
    EXPECT_EQ(show->perfDurationMs, 300);

    const auto perfReset = parseCommand({"show", "--pid", "1", "--perf", "100", "--perf"});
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
    expectParse({"show", "1", "--open-file"}, {"--open-file cannot be used with the 'show' command. Did you mean --open-files?"});
    expectParse({"top", "--open-files"}, {"--open-files cannot be used with the 'top' command. Did you mean --open-file?"});
    expectParse({"top", "--open-file=a", "--open-files"}, {"--open-files cannot be used with the 'top' command.\n"});
    expectParse({"system", "--open-file"}, {"--open-file cannot be used with the 'system' command.\n"});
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
        {.args = {"top", "--mem", "--sample", "20"}, .option = "--sample and --mem", .conflict = "cannot be combined"},
        {.args = {"top", "--io", "--mem", "--watch", "-o", "json"}, .option = "--io", .conflict = "--mem"},
        {.args = {"list", "--output", "json", "--field", "pid"}, .option = "--field", .conflict = "--output"},
        {.args = {"list", "--field", "pid", "--output", "table"}, .option = "--field", .conflict = "--output"},
        {.args = {"pid", "1", "--field", "pid", "--columns", "pid"}, .option = "--field", .conflict = "--columns"},
        {.args = {"show", "1", "--field", "pid", "--columns", "pid", "-o", "tree"},
         .option = "--field", .conflict = "--output"},
        {.args = {"list", "--columns", "pid", "--output", "vertical"}, .option = "--columns", .conflict = "--output vertical"},
        {.args = {"show", "1", "--output", "tree", "--columns", "rss"}, .option = "--columns", .conflict = "--output tree"},
        {.args = {"pid", "1", "--columns", "pid", "-o", "tree"}, .option = "--columns", .conflict = "--output tree"},
        {.args = {"name", "worker", "-o", "tree", "--columns", "rss", "-o", "vertical"},
         .option = "--columns", .conflict = "--output vertical"},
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

    for (const auto* format : {"table", "json", "ndjson", "csv", "tree"}) {
        expectParse({"show", "1", "--ancestors", "-o", format}, {"--ancestors", "--output", format});
    }
    expectParse({"pid", "1", "--ancestors", "--field", "pid"}, {"--ancestors", "--field"});
    expectParse({"show", "1", "--columns", "name", "--ancestors"}, {"--ancestors", "--columns"});
    expectParse({"pid", "1", "--ancestors", "--threads", "--output", "vertical"});
    expectParse({"list", "--brief", "--columns", "pid"});
    expectParse({"list", "--output", "tree", "--columns", "rss"});
    expectParse({"name", "worker", "--columns", "name", "-o", "tree"});
    expectParse({"user", "alice", "-o", "vertical", "--columns=pid,name,rss", "--output=tree", "--no-truncate-cmdline"});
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
        {"list", "--user", "www-data", "--sort-by", "rss", "--sort-order", "desc", "--count", "5"},
        {"show", "--pid", "1", "--children", "--open-files"},
        {"show", "1234", "--ancestors"},
        {"system", "--watch", "1"},
        {"system", "--sample", "1000", "--watch", "2"},
        {"top"},
        {"top", "--columns", "user,cmdline"},
        {"top", "--columns", "user,cmdline", "--no-truncate-cmdline"},
        {"top", "--io", "--count", "10"},
        {"top", "--io", "--sample", "100"},
        {"top", "--pid", "241,270"},
        {"top", "--output", "json"},
        {"top", "--watch", "2"},
        {"top", "--watch", "60", "--output", "ndjson"},
        {"top", "--pid", "1", "--columns", "name,start-ticks", "--watch", "1", "-o", "ndjson"},
        {"top", "--user", "www-data", "--count", "10"},
        {"top", "--local-port", "8080", "--watch"},
        {"summary"},
        {"summary", "--name", "worker", "--watch", "5"},
        {"summary", "--watch", "5", "--iterations", "10", "-o", "ndjson"},
        {"summary", "--net-state", "established"},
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
        {"summary", "--subtree", "241"},
        {"top", "--subtree", "241", "--watch"},
        {"list", "--subtree", "241", "-o", "tree", "--columns", "pid,user,rss"},
        {"list", "--name", "nginx"},
        {"list", "--user", "root"},
        {"list", "--uid", "1000"},
        {"list", "--state", "Z"},
        {"list", "--state", "R,D"},
        {"list", "--cmdline", "worker"},
        {"list", "--exec-path", "/usr/bin"},
        {"list", "--name-regex", "^(fire|chrom)"},
        {"list", "--name-regex", "^python3?$"},
        {"list", "--cmdline-regex", R"(\.py$)"},
        {"list", "--exec-path-regex", R"(/bin/python3(\.\d+)?$)"},
        {"list", "--min-rss", "51200"},
        {"list", "--max-rss", "102400"},
        {"list", "--cwd", "/mnt/backup"},
        {"list", "--cwd-regex", "^/mnt/backup(/|$)"},
        {"list", "--open-file", "(deleted)"},
        {"list", "--open-file-regex", "^/mnt/backup(/|$)"},
        {"list", "--min-vm", "1024"},
        {"list", "--max-vm", "524288"},
        {"list", "--min-threads", "4"},
        {"list", "--max-threads", "16"},
        {"list", "--min-priority", "0"},
        {"list", "--max-priority", "19"},
        {"list", "--local-port", "8080"},
        {"list", "--remote-port", "443"},
        {"list", "--local-addr", "127.0."},
        {"list", "--net-state", "listen", "--local-addr-regex", R"(^(0\.0\.0\.0|::)$)"},
        {"list", "--remote-addr", "10.0.0"},
        {"list", "--remote-addr-regex", R"(^(::ffff:)?192\.168\.)"},
        {"list", "--net-protocol", "tcp"},
        {"list", "--net-protocol", "tcp,tcp6", "--net-state", "listen"},
        {"list", "--net-state", "listen"},
        {"list", "--field", "pid"},
        {},
        {"list", "--name", "bash"},
        {"list", "--sort-by", "rss", "--sort-order", "desc"},
        {"list", "--user", "myuser", "--sort-by", "cpu-time", "--sort-order", "desc"},
        {"show", "--pid", "1234"},
        {"show", "--pid", "1234", "--children", "--threads", "--open-files", "--network"},
        {"list", "--name", "nginx", "--count", "1", "--field", "pid"},
        {"show", "--pid", "1234", "--network"},
        {"list", "--user", "myuser", "--output", "json"},
        {"list", "--columns", "pid,name,state,rss", "--output", "csv"},
        {"list", "--output", "tree"},
        {"list", "--columns", "pid,user,rss", "--output", "tree"},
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

TEST(ArgsTest, ParseCommandLineNoCommand) {
    for (const auto& args : std::to_array<std::vector<std::string>>({{}, {"-o", "csv"}})) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parseCommand(args);
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->command, "list");
        EXPECT_FALSE(parsed->briefMode);
        EXPECT_TRUE(parsed->selectedColumns.empty());
    }

    const auto renamed = parseCommand({}, "top");
    ASSERT_TRUE(renamed);
    EXPECT_EQ(renamed->command, "list");

    const auto empty = parseCommand({}, nullptr);
    ASSERT_TRUE(empty);
    EXPECT_EQ(empty->command, "list");
}

TEST(ArgsTest, ParseCommandLineMultipleOptions) {
    const auto parsed = parseCommand({
        "list",
        "--name", "chrome",
        "-u", "user1",
        "-s", "S",
        "--columns", "pid,name,cmdline",
        "--brief",
        "--no-truncate-cmdline",
        "--output", "csv",
        "--ppid", "1000",
    });
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "list");
    ASSERT_TRUE(parsed->name);
    EXPECT_EQ(*parsed->name, "chrome");
    ASSERT_TRUE(parsed->user);
    EXPECT_EQ(*parsed->user, "user1");
    ASSERT_TRUE(parsed->stateFilter);
    EXPECT_EQ(*parsed->stateFilter, 'S');
    ASSERT_EQ(parsed->selectedColumns.size(), 3);
    EXPECT_EQ(parsed->selectedColumns[0], "pid");
    EXPECT_EQ(parsed->selectedColumns[1], "name");
    EXPECT_EQ(parsed->selectedColumns[2], "cmdline");
    EXPECT_TRUE(parsed->briefMode);
    EXPECT_TRUE(parsed->noTruncateCmdline);
    ASSERT_TRUE(parsed->outputFormat);
    EXPECT_EQ(*parsed->outputFormat, "csv");
    ASSERT_TRUE(parsed->ppidFilter);
    EXPECT_EQ(*parsed->ppidFilter, 1000);
}

TEST(ArgsTest, ParseCommandLineRejectsInvalidColumns) {
    ASSERT_FALSE(parseCommand({"list", "--columns", "pid,name,not-a-column"}));
}

TEST(ArgsTest, CwdIsValidColumn) {
    const auto parsed = parseCommand({"list", "--columns", "pid,name,cwd"});
    ASSERT_TRUE(parsed);
    ASSERT_EQ(parsed->selectedColumns.size(), 3U);
    EXPECT_EQ(parsed->selectedColumns[2], "cwd");
}

TEST(ArgsTest, ParseCommandLinePositionalPidCommand) {
    const auto parsed = parseCommand({"pid", "1234", "--threads"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "pid");
    ASSERT_TRUE(parsed->pid);
    EXPECT_EQ(*parsed->pid, 1234);
    EXPECT_TRUE(parsed->showThreads);
}

TEST(ArgsTest, ParseCommandLinePositionalNameCommand) {
    const auto parsed = parseCommand({"name", "firefox"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "name");
    ASSERT_TRUE(parsed->name);
    EXPECT_EQ(*parsed->name, "firefox");
}

TEST(ArgsTest, ParseCommandLinePositionalUserCommand) {
    const auto parsed = parseCommand({"user", "root"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "user");
    ASSERT_TRUE(parsed->user);
    EXPECT_EQ(*parsed->user, "root");
}

TEST(ArgsTest, ParseCommandLineRejectsOutOfRangeLongPid) {
    ASSERT_FALSE(parseCommand({"show", "--pid", "9223372036854775807"}));
}

TEST(ArgsTest, ParseCommandLineRejectsOutOfRangePositionalPid) {
    EXPECT_FALSE(parseCommand({"pid", "4294967297"}));
    ASSERT_FALSE(parseCommand({"pid", "9223372036854775807"}));
}

TEST(ArgsTest, ParseCommandLineRejectsOutOfRangePpid) {
    ASSERT_FALSE(parseCommand({"list", "--ppid", "-9223372036854775807"}));
}

TEST(ArgsTest, ParseNumericLimits) {
    const auto check = [](const char* option, auto member, auto expected) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"list", option, std::to_string(expected)});
        ASSERT_TRUE(parsed);
        const auto& value = (*parsed).*member;
        ASSERT_TRUE(value);
        EXPECT_EQ(*value, expected);
    };
    check("--min-rss", &ParsedArguments::minRssKb, 1024LL);
    if constexpr (sizeof(long) > sizeof(int)) check("--min-rss", &ParsedArguments::minRssKb, 2147483648LL);
    check("--max-rss", &ParsedArguments::maxRssKb, 8192LL);
    check("--min-vm", &ParsedArguments::minVmKb, 4096LL);
    check("--max-vm", &ParsedArguments::maxVmKb, 524288LL);
    check("--min-threads", &ParsedArguments::minThreads, 4L);
    check("--max-threads", &ParsedArguments::maxThreads, 16L);
    check("--min-priority", &ParsedArguments::minPriority, 0);
    check("--max-priority", &ParsedArguments::maxPriority, 19);
}

TEST(ArgsTest, RejectsMultipleLeadingSigns) {
    for (const char* option : {"--min-rss", "--min-priority"}) {
        EXPECT_FALSE(parseCommand({"list", option, "+-1"})) << option;
        EXPECT_FALSE(parseCommand({"list", option, "++1"})) << option;
    }
}

TEST(ArgsTest, UidFilterIsSet) {
    constexpr uint32_t kTestUid = 1000;
    const auto parsed = parseCommand({"list", "--uid", "1000"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->uidFilter);
    EXPECT_EQ(*parsed->uidFilter, kTestUid);
}

TEST(ArgsTest, CmdlineFilterIsSet) {
    const auto parsed = parseCommand({"list", "--cmdline", "--config"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->cmdlineFilter);
    EXPECT_EQ(*parsed->cmdlineFilter, "--config");
}

TEST(ArgsTest, EnvFlagIsSet) {
    for (const std::string option : {"--env", "--environment"}) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"show", "--pid", "1", option});
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(parsed->showEnv);
        EXPECT_FALSE(parsed->showMemoryMaps);
    }
}

TEST(ArgsTest, PerfFlagIsSet) {
    const auto parsed = parseCommand({"show", "--pid", "1", "--perf"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->showPerf);
    EXPECT_EQ(parsed->perfDurationMs, 200);
}

TEST(ArgsTest, PerfFlagWithCustomDuration) {
    const auto parsed = parseCommand({"show", "--pid", "1", "--perf", "500"});
    ASSERT_TRUE(parsed);
    EXPECT_TRUE(parsed->showPerf);
    EXPECT_EQ(parsed->perfDurationMs, 500);
}

TEST(ArgsTest, TopRejectsNonJsonOutputFormat) {
    EXPECT_FALSE(parseCommand({"top", "--output", "csv"}));
}

TEST(ArgsTest, SystemRejectsNonJsonOutputFormat) {
    EXPECT_FALSE(parseCommand({"system", "--output", "vertical"}));
}

TEST(ArgsTest, ParseTextFilters) {
    struct Case {
        const char* option;
        const char* value;
        std::optional<std::string> ParsedArguments::*member;
    };
    const auto cases = std::to_array<Case>({
        {.option = "--name", .value = "[", .member = &ParsedArguments::name},
        {.option = "--name-regex", .value = "fire.*", .member = &ParsedArguments::nameRegexPattern},
        {.option = "--cmdline-regex", .value = "^/usr/bin/", .member = &ParsedArguments::cmdlineRegexPattern},
        {.option = "--exec-path", .value = "/usr/bin", .member = &ParsedArguments::executablePathFilter},
        {.option = "--exec-path-regex", .value = "^/usr/bin/.*", .member = &ParsedArguments::executablePathRegexPattern},
        {.option = "--cwd", .value = "/mnt/backup", .member = &ParsedArguments::cwdFilter},
        {.option = "--cwd-regex", .value = "^/mnt/", .member = &ParsedArguments::cwdRegexPattern},
        {.option = "--open-file", .value = "(deleted)", .member = &ParsedArguments::openFileFilter},
        {.option = "--open-file-regex", .value = "^/mnt/", .member = &ParsedArguments::openFileRegexPattern},
        {.option = "--local-addr", .value = "127.0.", .member = &ParsedArguments::networkLocalAddrFilter},
        {.option = "--local-addr-regex", .value = "^::$", .member = &ParsedArguments::networkLocalAddrRegexPattern},
        {.option = "--remote-addr", .value = "10.0.0", .member = &ParsedArguments::networkRemoteAddrFilter},
        {.option = "--remote-addr-regex", .value = R"(^192\.168\.)", .member = &ParsedArguments::networkRemoteAddrRegexPattern},
    });
    for (const auto& [option, value, member] : cases) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"list", option, value});
        ASSERT_TRUE(parsed);
        EXPECT_EQ((*parsed).*member, std::string_view(value));
    }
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

TEST(ArgsTest, ParseRemotePort) {
    const auto parsed = parseCommand({"list", "--remote-port", "443"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->networkRemotePort);
    EXPECT_EQ(*parsed->networkRemotePort, 443);
}

TEST(ArgsTest, ParseNetProtocolUppercasesInput) {
    const auto parsed = parseCommand({"list", "--net-protocol", "tcp"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->networkProtocol);
    EXPECT_EQ(*parsed->networkProtocol, "TCP");

    for (const auto& [input, expected] : std::to_array<std::pair<const char*, const char*>>({
             {"tcp,TCP", "TCP"}, {"tcP6,TcP,TCP6", "TCP,TCP6"}, {"udp6,udp", "UDP,UDP6"},
             {"udp,TCP", "TCP,UDP"}, {"uDp6,TCP6", "TCP6,UDP6"}, {"udp6,udp,tcp6,tcp,tcp", "TCP,TCP6,UDP,UDP6"},
         })) {
        SCOPED_TRACE(input);
        const auto list = parseCommand({"top", "--net-protocol", input});
        ASSERT_TRUE(list);
        EXPECT_EQ(list->networkProtocol, expected);
    }
}

TEST(ArgsTest, ParseNetStateUppercasesInput) {
    const auto parsed = parseCommand({"list", "--net-state", "listen"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->networkState);
    EXPECT_EQ(*parsed->networkState, "LISTEN");
}

TEST(ArgsTest, NetStateAndNetProtocolKeepEachOther) {
    for (const auto& parsed : {
             parseCommand({"list", "--net-state", "established", "--net-protocol", "tcp"}),
             parseCommand({"list", "--net-protocol", "tcp", "--net-state", "established"}),
         }) {
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->networkState, "ESTABLISHED");
        EXPECT_EQ(parsed->networkProtocol, "TCP");
    }
}

TEST(ArgsTest, ParseTopWithNameAndUserFilters) {
    const auto parsed = parseCommand({"top", "--name", "firefox", "--user", "root"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "top");
    ASSERT_TRUE(parsed->name);
    EXPECT_EQ(*parsed->name, "firefox");
    ASSERT_TRUE(parsed->user);
    EXPECT_EQ(*parsed->user, "root");
}

// The built-in --help text must document the top command's options so users can
// discover them without reading docs/usage.md; --watch applies to top as well.
TEST(PrintUsageTest, DocumentsTopOptions) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_NE(out.find("--count"), std::string::npos);
    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  --io +[^\n]*CPU%[^\n]*same sample)")));
    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  --mem +[^\n]*Excludes --io and --sample)")));
    EXPECT_TRUE(std::regex_search(out, std::regex(
        R"(\n  --output json +Emit the ranking as a JSON array\n  --output ndjson +Write one JSON object per process )")));
    EXPECT_TRUE(out.contains("--sample <MS>"));
    EXPECT_TRUE(out.contains("default 500 for top, 200 for system"));
    EXPECT_TRUE(out.contains("In top, they take the place of the name."));
    EXPECT_TRUE(out.contains("-p, --pid <pid,...>"));
    EXPECT_TRUE(out.contains("--subtree <pid>"));
    EXPECT_TRUE(out.contains("-s, --state <char,...>"));
    EXPECT_TRUE(out.contains("--net-protocol <proto,...>"));
    EXPECT_TRUE(out.contains("commas without spaces. For show, give one PID."));
    // The --watch line must name the top command, not only system.
    const std::string::size_type watchPos = out.find("--watch");
    ASSERT_NE(watchPos, std::string::npos);
    const std::string::size_type lineEnd = out.find('\n', watchPos);
    EXPECT_NE(out.substr(watchPos, lineEnd - watchPos).find("top"), std::string::npos);
    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  --iterations <N> +[^\n]*--watch[^\n]*N reports)")));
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
    EXPECT_TRUE(out.contains("For top, system, and summary, use json or ndjson."));
    EXPECT_TRUE(out.contains("Write one JSON object per process with report_time"));
    EXPECT_TRUE(out.contains("Use --output ndjson for a stream."));
}

TEST(PrintUsageTest, DistinguishesInspectionOptionsFromConnectionFilters) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  show <pid> +[^\n]*show --pid <pid>)"))) << out;
    const auto start = out.find("Inspection options");
    ASSERT_NE(start, std::string::npos);
    const auto inspection = out.substr(start, out.find("\n\n", start) - start);
    for (const auto* option : {"show", "pid", "--ancestors", "--children", "--perf [ms]", "--network"}) {
        EXPECT_TRUE(inspection.contains(option)) << option;
    }
    EXPECT_FALSE(inspection.contains("--local-port"));
    const auto filters = out.find("Connection filters");
    ASSERT_NE(filters, std::string::npos);
    EXPECT_NE(out.find("--local-port <port>", filters), std::string::npos);
}

TEST(PrintUsageTest, DocumentsSummaryCommand) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();

    const auto summary = out.find("  summary ");
    ASSERT_NE(summary, std::string::npos);
    EXPECT_TRUE(out.contains("system and summary write one object per report with report_time."));
    EXPECT_TRUE(std::regex_search(out, std::regex(R"(\n  --watch [^\n]*summary)")));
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

    EXPECT_TRUE(out.contains("For list, name and user, tree also accepts columns."));
    EXPECT_TRUE(out.contains("The indented name always comes last."));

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
TEST(ArgsTest, ParseSummaryCommand) {
    const auto parsed = parseCommand({"summary"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "summary");
    EXPECT_FALSE(parsed->watchIntervalSeconds);

    const auto watch = parseCommand({"summary", "--watch", "-o", "ndjson"});
    ASSERT_TRUE(watch);
    EXPECT_EQ(watch->watchIntervalSeconds, 2);
    EXPECT_EQ(watch->outputFormat, "ndjson");
    const auto interval = parseCommand({"summary", "--watch=5"});
    ASSERT_TRUE(interval);
    EXPECT_EQ(interval->watchIntervalSeconds, 5);
}

TEST(HasStaticProcessFilterTest, DistinguishesZeroFromNoFilter) {
    ParsedArguments args;
    args.command = "top";
    EXPECT_FALSE(hasStaticProcessFilter(args));

    for (const char* option : {"--uid", "--ppid"}) {
        SCOPED_TRACE(option);
        const auto parsed = parseCommand({"top", option, "0"});
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(hasStaticProcessFilter(*parsed));
    }
}

TEST(ArgsTest, ParseSignalCommandWithSignalName) {
    const auto parsed = parseCommand({"signal", "1234", "TERM"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "signal");
    ASSERT_TRUE(parsed->pid);
    EXPECT_EQ(*parsed->pid, 1234);
    ASSERT_TRUE(parsed->signalNumber);
    EXPECT_EQ(*parsed->signalNumber, SIGTERM);
}

TEST(ArgsTest, ParseSignalCommandAcceptsSigPrefixAndCase) {
    const auto parsed = parseCommand({"signal", "1234", "sigKILL"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->signalNumber);
    EXPECT_EQ(*parsed->signalNumber, SIGKILL);
}

TEST(ArgsTest, ParseSignalCommandWithNumber) {
    const auto parsed = parseCommand({"signal", "1234", "9"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->signalNumber);
    EXPECT_EQ(*parsed->signalNumber, SIGKILL); // signal 9 == SIGKILL

    const auto last = parseCommand({"signal", "1234", "64"});
    ASSERT_TRUE(last);
    EXPECT_EQ(last->signalNumber, 64);
}

TEST(ArgsTest, ParseSignalCommandAllowsZeroAsExistenceProbe) {
    const auto parsed = parseCommand({"signal", "1234", "0"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->signalNumber);
    EXPECT_EQ(*parsed->signalNumber, 0);
}

TEST(ArgsTest, PrintUsageMentionsSignalCommand) {
    testing::internal::CaptureStdout();
    printUsage();
    const std::string out = testing::internal::GetCapturedStdout();
    EXPECT_NE(out.find("signal"), std::string::npos);
}

TEST(ArgsTest, ParseReniceCommandWithPositiveNice) {
    constexpr int kNice = 19;
    const auto parsed = parseCommand({"renice", "1234", "19"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "renice");
    ASSERT_TRUE(parsed->pid);
    EXPECT_EQ(*parsed->pid, 1234);
    ASSERT_TRUE(parsed->niceValue);
    EXPECT_EQ(*parsed->niceValue, kNice);
}

TEST(ArgsTest, ParseReniceCommandWithNegativeNice) {
    constexpr int kNice = -20;
    const auto parsed = parseCommand({"renice", "1234", "-20"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->niceValue);
    EXPECT_EQ(*parsed->niceValue, kNice);
}

TEST(ArgsTest, ParseAffinityCommandSingleCpu) {
    const auto parsed = parseCommand({"affinity", "1234", "2"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->command, "affinity");
    ASSERT_TRUE(parsed->pid);
    EXPECT_EQ(*parsed->pid, 1234);
    ASSERT_TRUE(parsed->affinityCpus);
    EXPECT_EQ(*parsed->affinityCpus, (std::vector<int>{2}));
}

TEST(ArgsTest, ParseAffinityCommandListWithRangeSortedUnique) {
    const auto parsed = parseCommand({"affinity", "1234", "3,0,2-3,5-5,1022-1023"});
    ASSERT_TRUE(parsed);
    ASSERT_TRUE(parsed->affinityCpus);
    EXPECT_EQ(*parsed->affinityCpus, (std::vector<int>{0, 2, 3, 5, 1022, 1023}));
}

class OptionValueTest : public testing::Test {
protected:
    std::ostringstream error;

    void SetUp() override { originalError = std::cerr.rdbuf(error.rdbuf()); }
    void TearDown() override { std::cerr.rdbuf(originalError); }

    void expectRejection(const std::vector<std::string>& args,
                         std::initializer_list<std::string_view> diagnostics) {
        SCOPED_TRACE(testing::PrintToString(args));
        error.str("");
        EXPECT_FALSE(parseCommand(args));
        const auto message = error.str();
        EXPECT_TRUE(message.starts_with("Error: ")) << message;
        EXPECT_EQ(std::ranges::count(message, '\n'), 1) << message;
        for (const auto diagnostic : diagnostics) {
            EXPECT_TRUE(message.contains(diagnostic)) << message;
        }
    }

private:
    std::streambuf* originalError = nullptr;
};

TEST_F(OptionValueTest, AcceptsEveryOptionInHelp) {
    const auto commands = std::to_array<std::vector<std::string>>({
        {"list"}, {"show", "1"}, {"top"}, {"system"}, {"summary"}, {"pid", "1"},
        {"name", "worker"}, {"user", "root"}, {"signal", "1", "0"}, {"renice", "1", "5"}, {"affinity", "1", "0"},
    });
    const auto accepts = [](std::vector<std::string> args, const std::string& option) {
        if (option == "--iterations") args.emplace_back("--watch");
        args.push_back(option);
        if (parseCommand(args)) return true;
        args.emplace_back();
        for (const auto* value : {"1", "pid", "R", "asc", "json", "tcp", "listen"}) {
            args.back() = value;
            if (parseCommand(args)) return true;
        }
        return false;
    };

    testing::internal::CaptureStdout();
    printUsage();
    std::istringstream lines(testing::internal::GetCapturedStdout());
    const std::regex commandList(" for ([a-z, ]+)");
    std::vector<std::string> named;
    std::map<std::string, std::set<std::string>> documented; // An option can stand below several headings.
    for (std::string line; std::getline(lines, line);) {
        if (!line.starts_with(' ') && line.ends_with(':')) {
            named.clear();
            std::smatch match;
            if (std::regex_search(line, match, commandList)) {
                auto names = match[1].str();
                std::ranges::replace(names, ',', ' ');
                named = utils::split(names, ' ', true);
                std::erase(named, "and");
            } else if (line.ends_with(" command options:")) {
                named.push_back(utils::toLower(line.substr(0, line.find(' '))));
            }
        }
        if (!line.starts_with("  -")) continue;
        std::istringstream words(line);
        for (std::string option; words >> option && option.starts_with('-');) {
            if (option.ends_with(',')) option.pop_back();
            auto& expected = documented[option];
            for (const auto& name : named) {
                if (!line.contains("(not for " + name + ")")) expected.insert(name);
            }
        }
    }
    for (const std::string option : {"-o", "--output"}) documented[option].insert({"top", "system", "summary"}); // Named below the option.

    for (const auto& [option, expected] : documented) {
        SCOPED_TRACE(option);
        std::set<std::string> actual;
        for (const auto& command : commands) {
            if (accepts(command, option)) actual.insert(command.front());
        }
        EXPECT_FALSE(actual.empty());
        if (!expected.empty()) { EXPECT_EQ(actual, expected); }
    }
}

TEST_F(OptionValueTest, SortKeysAreColumns) {
    constexpr auto keys = std::to_array<SortFieldSpec>({
        {.name = "pid", .field = ProcessSortField::pid},
        {.name = "ppid", .field = ProcessSortField::ppid},
        {.name = "uid", .field = ProcessSortField::uid},
        {.name = "user", .field = ProcessSortField::user},
        {.name = "name", .field = ProcessSortField::name},
        {.name = "state", .field = ProcessSortField::state},
        {.name = "rss", .field = ProcessSortField::rss},
        {.name = "vm", .field = ProcessSortField::vmsize},
        {.name = "swap", .field = ProcessSortField::swap},
        {.name = "threads", .field = ProcessSortField::threads},
        {.name = "start-time", .field = ProcessSortField::startTime},
        {.name = "cmdline", .field = ProcessSortField::cmdline},
        {.name = "exec-path", .field = ProcessSortField::executablePath},
        {.name = "cwd", .field = ProcessSortField::cwd},
        {.name = "cpu-time", .field = ProcessSortField::cpuTime},
        {.name = "cpu-user-time", .field = ProcessSortField::cpuUserTime},
        {.name = "cpu-kernel-time", .field = ProcessSortField::cpuKernelTime},
        {.name = "io-read", .field = ProcessSortField::ioReadBytes},
        {.name = "io-write", .field = ProcessSortField::ioWriteBytes},
        {.name = "priority", .field = ProcessSortField::priority},
    });
    for (const auto& spec : sortFieldSpecs()) {
        const auto expected = std::ranges::find(keys, spec.name, &SortFieldSpec::name);
        ASSERT_NE(expected, keys.end()) << spec.name;
        EXPECT_EQ(spec.field, expected->field) << spec.name;
    }

    for (const auto& [name, expectedField] : keys) {
        const std::string key(name);
        SCOPED_TRACE(key);
        const auto parsed = parseCommand({"list", "--sort-by", key});
        ASSERT_TRUE(parsed);
        ASSERT_TRUE(parsed->sortBy);
        EXPECT_EQ(*parsed->sortBy, expectedField);

        const auto hint = std::format(
            "Error: Invalid sort field '-{0}'. For descending order use --sort-by {0} --sort-order desc.\n", key);
        expectRejection({"list", "--sort-by=-" + key}, {hint});
        expectRejection({"list", "--sort-by", "-" + key}, {hint});

        for (const auto& [order, expectedOrder] : std::to_array<std::pair<const char*, SortOrder>>({
                 {"asc", SortOrder::asc}, {"desc", SortOrder::desc},
             })) {
            SCOPED_TRACE(order);
            const auto ordered = parseCommand({"list", "--sort-by", key, "--sort-order", order});
            ASSERT_TRUE(ordered);
            EXPECT_EQ(ordered->command, "list");
            ASSERT_TRUE(ordered->sortBy);
            EXPECT_EQ(*ordered->sortBy, expectedField);
            EXPECT_EQ(ordered->sortOrder, expectedOrder);
        }

        const auto columns = parseCommand({"list", "--sort-by", key, "--columns", key});
        ASSERT_TRUE(columns);
        EXPECT_EQ(columns->sortBy, expectedField);
        EXPECT_EQ(columns->selectedColumns, std::vector<std::string>{key});
        const auto field = parseCommand({"list", "--field", key});
        ASSERT_TRUE(field);
        EXPECT_EQ(field->singleField, key);
    }
    const auto normalized = parseCommand({"list", "--sort-by", "PID", "--field", " PID "});
    ASSERT_TRUE(normalized);
    EXPECT_EQ(normalized->sortBy, ProcessSortField::pid);
    EXPECT_EQ(normalized->singleField, "pid");
    expectRejection({"list", "--sort-by=-nice"}, {"Invalid sort field '-nice'.\n"});
    expectRejection({"list", "--sort-by", "-nice"}, {"--sort-by needs a value, but '-nice' follows.\n"});
}

TEST_F(OptionValueTest, RefusesMissingAndInvalidValues) {
    struct Case {
        std::string option;
        std::string invalidValue = "abc";
    };
    for (const auto& [option, invalid] : std::to_array<Case>({
             {.option = "--pid"}, {.option = "--subtree"}, {.option = "--ppid"}, {.option = "--uid"}, {.option = "--local-port"},
             {.option = "--min-rss"}, {.option = "--max-rss"}, {.option = "--min-vm"}, {.option = "--max-vm"},
             {.option = "--min-threads"}, {.option = "--max-threads"}, {.option = "--min-priority"}, {.option = "--max-priority"},
             {.option = "--sort-by"}, {.option = "--sort-order"}, {.option = "--columns"}, {.option = "--field"},
             {.option = "--output"}, {.option = "--net-protocol"}, {.option = "--net-state"},
             {.option = "--state", .invalidValue = "RS"},
             {.option = "--name-regex", .invalidValue = "["}, {.option = "--cmdline-regex", .invalidValue = "["},
             {.option = "--exec-path-regex", .invalidValue = "("}, {.option = "--remote-addr-regex", .invalidValue = "("},
             {.option = "--cwd-regex", .invalidValue = "("},
             {.option = "--open-file-regex", .invalidValue = "("},
             {.option = "--local-addr-regex", .invalidValue = "("},
         })) {
        expectRejection({"list", option}, {option + " requires a"});
        expectRejection({"list", option, invalid}, {"'" + invalid + "'"});
    }
    for (const std::string option : {"--name", "--user", "--cmdline", "--exec-path", "--cwd", "--open-file",
                                     "--local-addr", "--remote-addr", "--remote-port"}) {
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

TEST_F(OptionValueTest, RejectsInvalidSubtreeRoots) {
    for (const std::string value : {"", "0", "-1", "1,2", "1,1", "1,", "abc", "++2", "2147483648"}) {
        expectRejection({"list", "--subtree", value}, {"Invalid PID '" + value + "'"});
    }
    expectRejection({"summary", "--subtree", "--pid"}, {"--subtree needs a value"});
}

TEST_F(OptionValueTest, RejectsInvalidPidLists) {
    for (const auto& [list, part] : std::to_array<std::pair<const char*, const char*>>({
             {",2", ""}, {"1,", ""}, {"1,,2", ""}, {"0,2", "0"}, {"1,-2", "-2"},
             {"1,abc,2", "abc"}, {"1,2147483648", "2147483648"}, {"1,++2", "++2"},
             {"1, 2", " 2"}, {"1 ,2", "1 "}, {"1,2\t", "2\t"},
         })) {
        expectRejection({"list", "--pid", list}, {std::format("Invalid PID '{}'", part)});
    }
    for (const std::string value : {"1,2", "1,1"}) {
        for (const auto& words : std::to_array<std::vector<std::string>>({
                 {"show", value}, {"show", "--pid=" + value}, {"show", "-p", value}, {"pid", value},
                 {"signal", value, "0"}, {"renice", value, "5"}, {"affinity", value, "0"},
             })) {
            expectRejection(words, {words.front(), "one PID", value});
        }
    }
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
              .values = {"NOPE", "999", "65", "-1"},},
             {.command = "renice", .missing = "'renice' command requires a nice value (-20..19)", .invalid = "Invalid nice value",
              .values = {"20", "-21", "lots", "+-5", "+"},},
             {.command = "affinity", .missing = "'affinity' command requires a CPU list (e.g. 0,2-3)", .invalid = "Invalid CPU list",
              .values = {"3-1", "0,x", "0-", "x-1", "0,,2", "0,"},},
         })) {
        expectRejection({command, "1234"}, {missing});
        for (const auto& value : values) {
            expectRejection({command, "1234", value}, {invalid, "'" + value + "'"});
        }
    }
}

TEST_F(OptionValueTest, PreservesTracingStopAndValidatesOtherStates) {
    for (const auto& [input, expected] : std::to_array<std::pair<const char*, char>>({
             {"R", 'R'}, {"S", 'S'}, {"D", 'D'}, {"T", 'T'}, {"Z", 'Z'},
             {"X", 'X'}, {"K", 'K'}, {"W", 'W'}, {"P", 'P'}, {"I", 'I'},
             {"r", 'R'}, {"s", 'S'}, {"d", 'D'}, {"t", 't'}, {"z", 'Z'},
             {"x", 'X'}, {"k", 'K'}, {"w", 'W'}, {"p", 'P'}, {"i", 'I'},
         })) {
        SCOPED_TRACE(input);
        const auto parsed = parseCommand({"list", "--state", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->stateFilter, expected);
    }
    expectRejection({"list", "--state", "A"}, {"Invalid state", "'A'"});
    expectRejection({"list", "--state="}, {"Invalid state ''"});
    for (const auto& [list, part] : std::to_array<std::pair<const char*, const char*>>({
             {",R", ""}, {"R,", ""}, {"R,,D", ""}, {"R,q,D", "q"}, {"R,DS", "DS"},
             {"R, D", " D"}, {"R ,D", "R "}, {"R,D\t", "D\t"},
         })) {
        expectRejection({"list", "-s", list}, {std::format("Invalid state '{}'", part)});
    }
}

TEST_F(OptionValueTest, RejectsNegativePpidMemoryAndThreadLimits) {
    for (const std::string option : {
             "--ppid", "--min-rss", "--max-rss", "--min-vm", "--max-vm", "--min-threads", "--max-threads",
         }) {
        const auto message = option == "--ppid" ? "Invalid PPID" : "Invalid value for " + option;
        expectRejection({"list", option, "-1"}, {message + " '-1'"});
        EXPECT_TRUE(parseCommand({"list", option, "0"})) << option;
    }
}

TEST_F(OptionValueTest, AcceptsNegativePriorityFilters) {
    constexpr int deadlineTask = -101;
    constexpr int interruptThread = -51;
    const auto parsed = parseCommand({"list", "--min-priority", "-101", "--max-priority", "-51"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->minPriority, deadlineTask);
    EXPECT_EQ(parsed->maxPriority, interruptThread);
}

TEST_F(OptionValueTest, AcceptsUnsignedUidThroughKernelMaximum) {
    for (const auto& [input, expected] : std::to_array<std::pair<const char*, uint32_t>>({
             {"0", 0U}, {"3000000000", 3000000000U}, {" +4294967294 ", 4294967294U},
         })) {
        SCOPED_TRACE(input);
        const auto parsed = parseCommand({"list", "--uid", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->uidFilter, expected);
    }
    for (const std::string input : {"4294967295", "4294967296", "3000000000x", "-1", "", " "}) {
        const auto message = "Invalid UID '" + input + "'";
        expectRejection({"list", "--uid", input}, {message});
        expectRejection({"list", "--uid=" + input}, {message});
    }
}

TEST_F(OptionValueTest, TextOptionsTakeAnyNextWordAndNameUserRejectDashes) {
    const auto parsed = parseCommand({
        "list",
        "--name", "--brief",
        "-u", "--help",
        "--cmdline", "--watch",
        "--exec-path", "--user=root",
        "--name-regex", "-o",
        "--cmdline-regex", "--brief",
        "--exec-path-regex", "--output",
        "--cwd", "--brief",
        "--cwd-regex", "--help",
        "--open-file", "--brief",
        "--open-file-regex", "--help",
        "--local-addr", "--user",
        "--local-addr-regex", "--help",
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
    EXPECT_EQ(parsed->cwdFilter, "--brief");
    EXPECT_EQ(parsed->cwdRegexPattern, "--help");
    EXPECT_EQ(parsed->openFileFilter, "--brief");
    EXPECT_EQ(parsed->openFileRegexPattern, "--help");
    EXPECT_EQ(parsed->networkLocalAddrFilter, "--user");
    EXPECT_EQ(parsed->networkLocalAddrRegexPattern, "--help");
    EXPECT_EQ(parsed->networkRemoteAddrFilter, "-b");
    EXPECT_EQ(parsed->networkRemoteAddrRegexPattern, "--pid");

    const auto attached = parseCommand({
        "list", "--name=--user", "--cmdline=--config=a", "--exec-path=--output json",
        "--cwd=", "--open-file=", "--local-addr=", "--remote-addr=", "--name-regex=--brief",
    });
    ASSERT_TRUE(attached);
    EXPECT_EQ(attached->name, "--user");
    EXPECT_EQ(attached->cmdlineFilter, "--config=a");
    EXPECT_EQ(attached->executablePathFilter, "--output json");
    EXPECT_EQ(attached->cwdFilter, "");
    EXPECT_EQ(attached->openFileFilter, "");
    EXPECT_EQ(attached->networkLocalAddrFilter, "");
    EXPECT_EQ(attached->networkRemoteAddrFilter, "");
    EXPECT_EQ(attached->nameRegexPattern, "--brief");

    for (const char* dashWord : {"--brief", "--config", "-x", "-"}) {
        expectRejection({"name", dashWord}, {std::string("'") + dashWord + "'", "Use list --brief --name TEXT"});
        expectRejection({"user", dashWord}, {std::string("'") + dashWord + "'", "Use list --brief --user TEXT"});
    }
    expectRejection({"user", "--name=worker"}, {"'--name=worker'", "Use list --brief --user TEXT"});
}

TEST_F(OptionValueTest, ShowAcceptsPositionalPidAndRefusesSecondPid) {
    const auto plain = parseCommand({"show", "1234"});
    ASSERT_TRUE(plain);
    EXPECT_EQ(plain->command, "show");
    EXPECT_EQ(plain->pid, 1234);

    const auto withFlags = parseCommand({"show", "1234", "--threads", "--network"});
    ASSERT_TRUE(withFlags);
    EXPECT_EQ(withFlags->command, "show");
    EXPECT_EQ(withFlags->pid, 1234);
    EXPECT_TRUE(withFlags->showThreads);
    EXPECT_TRUE(withFlags->showNetworkConnections);

    const auto withOption = parseCommand({"show", "--pid", "1234"});
    ASSERT_TRUE(withOption);
    EXPECT_EQ(withOption->pid, 1234);

    const auto help = parseCommand({"show", "1234", "--help"});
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
             {"show", "--threads", "--help"}, {"top", "--watch", "-o", "json", "--help"},
             {"list", "--field", "pid", "-o", "json", "--help"},
             {"--help", "--bad"},
         })) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parseCommand(args);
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
             {"show", "--threads", "-V"}, {"top", "--io", "--mem", "--version"},
         })) {
        SCOPED_TRACE(testing::PrintToString(args));
        const auto parsed = parseCommand(args);
        ASSERT_TRUE(parsed);
        EXPECT_TRUE(parsed->showVersion);
        EXPECT_FALSE(parsed->showHelp);
    }
    expectRejection({"list", "--version=yes"}, {"--version does not take a value"});
    const auto text = parseCommand({"list", "-u", "--version", "--name", "-V"});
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
    const auto parsed = parseCommand({"list", "--net-protocol=tCp6"});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->networkProtocol, "TCP6");
    for (const char* list : {"tcp,udp6", "tcp6,udp", "udp6,TCP,udp6", "tcp,udp,tcp6", "tcp,udp,udp6",
                             "tcp,tcp6,udp6", "udp,tcp6,udp6", "tcp,foo", ",udp", "tcp,", "tcp,,tcp6",
                             "tcp, tcp6", "udp ,udp6", "tcp,tcp6,udp,udp6,sctp"}) {
        expectRejection({"summary", "--net-protocol", list},
                        {list, "TCP,TCP6", "UDP,UDP6", "TCP,UDP", "TCP6,UDP6", "all four"});
    }
}

TEST_F(OptionValueTest, RejectsUnknownNetworkStateAndListsValidNames) {
    for (const std::string value : {"LISTENING", "LISTEN,ESTABLISHED", "TCP,TCP6"}) {
        expectRejection({"list", "--net-state", value}, {
            "--net-state '" + value + "'",
            "ESTABLISHED SYN_SENT SYN_RECV FIN_WAIT1 FIN_WAIT2 TIME_WAIT CLOSE CLOSE_WAIT LAST_ACK LISTEN CLOSING UNKNOWN UNCONN",
        });
    }
    const auto parsed = parseCommand({"list", "--net-state=uNcOnN"});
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
        const auto parsed = parseCommand({"signal", "1", input});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->signalNumber, expected);
    }
}

TEST_F(OptionValueTest, ReadsAttachedValuesForOptionalArguments) {
    const auto list = parseCommand({"list", "--pid=1", "--local-port=443", "--field=pid"});
    ASSERT_TRUE(list);
    EXPECT_EQ(list->pid, 1);
    EXPECT_EQ(list->networkLocalPort, 443);
    EXPECT_EQ(list->singleField, "pid");

    const auto show = parseCommand({"show", "--pid=1", "--perf=50", "--network"});
    ASSERT_TRUE(show);
    EXPECT_EQ(show->perfDurationMs, 50);
    EXPECT_TRUE(show->showNetworkConnections);

    const auto system = parseCommand({"system", "--watch=3"});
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
    EXPECT_TRUE(parseCommand({"list", "--local-port", "8080"}));
    expectRejection({"list", "--local-port"}, {"--local-port requires a port"});
}

TEST_F(NetworkOptionTest, RequiresAPortForLocalPort) {
    for (const auto& args : std::to_array<std::vector<std::string>>({
             {"--local-port"}, {"list", "--local-port"}, {"name", "worker", "--local-port"},
             {"user", "sam", "--local-port"}, {"top", "--local-port"}, {"summary", "--local-port"},
         })) {
        expectRejection(args, {"--local-port requires a port"});
    }
    const auto parsed = parseCommand({"pid", "42", "--network", "--threads"});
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
        const auto ports = parseCommand({"list", "--local-port", text, "--remote-port", text});
        ASSERT_TRUE(ports) << port;
        EXPECT_EQ(ports->networkLocalPort, port);
        EXPECT_EQ(ports->networkRemotePort, port);
    }
    constexpr std::string_view watchHint = "Use whole seconds from 1 to 2147483647.";
    constexpr std::string_view perfHint = "Use whole milliseconds from 1 to 2147483647.";
    for (const auto* value : {"0", "0.5", ".5", "+.5", "-.5", "2147483648"}) {
        const auto quotedValue = "'" + std::string(value) + "'";
        expectRejection({"system", "--watch", value}, {"--watch", quotedValue, watchHint});
        expectRejection({"summary", "--watch", value}, {"--watch", quotedValue, watchHint});
        expectRejection({"pid", "42", "--perf", value}, {"--perf", quotedValue, perfHint});
        expectRejection({"top", "--sample", value}, {"--sample", quotedValue, perfHint});
    }
    expectRejection({"system", "--sample"}, {"--sample requires a positive integer argument."});
    expectRejection({"top", "--sample", "--io"}, {"--sample needs a value, but '--io' follows."});
    expectRejection({"system", "--sample="}, {"Invalid value for --sample ''", perfHint});
    expectRejection({"system", "--sample=-1"}, {"Invalid value for --sample '-1'", perfHint});
    expectRejection({"top", "--sample", "500ms"}, {"Invalid value for --sample '500ms'", perfHint});
    expectRejection({"top", "--watch", "2s"}, {"--watch", "'2s'", watchHint});
    expectRejection({"pid", "42", "--perf", "500ms"}, {"--perf", "'500ms'", perfHint});
    expectRejection({"pid", "42", "--perf", "-1"}, {"--perf", "'-1'", perfHint});
    expectRejection({"top", "--watch", "99999999999999999999"}, {"--watch", watchHint});

    const auto watch = parseCommand({"system", "--watch", "2147483647"});
    ASSERT_TRUE(watch);
    EXPECT_EQ(watch->watchIntervalSeconds, 2147483647);
    const auto perf = parseCommand({"pid", "42", "--perf", "2147483647"});
    ASSERT_TRUE(perf);
    EXPECT_EQ(perf->perfDurationMs, 2147483647);
    const auto sample = parseCommand({"system", "--sample", "2147483647"});
    ASSERT_TRUE(sample);
    EXPECT_EQ(sample->sampleDurationMs, 2147483647);
}

TEST_F(NetworkOptionTest, LeavesOptionsAndWordsAfterOptionalNumbers) {
    const auto parsed = parseCommand({"top", "--watch", "--state=Z"});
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
    const auto negPriority = parseCommand({"list", "--min-priority", "-10"});
    ASSERT_TRUE(negPriority);
    EXPECT_EQ(negPriority->minPriority, -10);
}

TEST_F(OptionValueTest, LimitErrorsSayWhatTheyExpect) {
    for (const std::string option : {"--min-rss", "--max-rss", "--min-vm", "--max-vm"}) {
        expectRejection({"list", option, "100MB"},
                        {option, "'100MB'", "Use whole KB, for example 102400 for 100 MiB."});
    }
    for (const char* command : {"top", "list"}) {
        expectRejection({command, "--count"}, {"--count requires a positive integer argument."});
        for (const std::string value : {"0", "-1", "1.5", "2147483648"}) {
            expectRejection({command, "--count", value},
                            {"Invalid value for --count '" + value + "'. Use a whole number, 1 or more."});
        }
    }
    for (const std::string option : {"--min-threads", "--max-threads"}) {
        expectRejection({"list", option, "-1"}, {option, "'-1'", "0 or more"});
    }
    for (const std::string option : {"--min-priority", "--max-priority"}) {
        expectRejection({"list", option, "high"}, {option, "'high'", "whole number"});
    }
}

TEST_F(OptionValueTest, IterationsRequireWatchAndAPositiveCount) {
    for (const std::string command : {"top", "system", "summary"}) {
        expectRejection({command, "--iterations", "2"}, {"--iterations requires --watch", "'" + command + "' command"});
        expectRejection({command, "--watch", "--iterations"}, {"--iterations requires a positive integer argument."});
        expectRejection({command, "--iterations", "--watch"}, {"--iterations needs a value, but '--watch' follows."});
        for (const std::string value : {"", "0", "-1", "1.5", "2s", "2147483648"}) {
            expectRejection({command, "--watch", "--iterations", value},
                            {"Invalid value for --iterations '" + value + "'. Use a whole number, 1 or more."});
        }
        const auto parsed = parseCommand({command, "--iterations=2147483647", "--watch"});
        ASSERT_TRUE(parsed);
        EXPECT_EQ(parsed->iterations, 2147483647);
        EXPECT_EQ(parsed->watchIntervalSeconds, 2);
        EXPECT_FALSE(parsed->topCount);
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
        EXPECT_FALSE(error.str().contains("Did you mean")) << error.str();
    }
}

TEST_F(OptionValueTest, SuggestsOnlyOptionsAcceptedByTheCommand) {
    const auto options = std::to_array<std::string>({
        "--help", "--version", "--pid=1", "--name=a", "--user=root", "--state=R", "--subtree=1", "--ppid=1", "--uid=0",
        "--min-rss=1", "--max-rss=2", "--min-threads=1", "--max-threads=2", "--cmdline=a", "--exec-path=a",
        "--cwd=a", "--cwd-regex=a",
        "--open-file=a", "--open-file-regex=a",
        "--name-regex=a", "--cmdline-regex=a", "--exec-path-regex=a", "--min-vm=1", "--max-vm=2",
        "--min-priority=1", "--max-priority=2", "--local-port=80", "--remote-port=443",
        "--local-addr=a", "--local-addr-regex=a", "--remote-addr=a",
        "--remote-addr-regex=a", "--net-protocol=tcp", "--net-state=listen", "--sort-by=pid", "--sort-order=asc",
        "--brief", "--columns=pid", "--field=pid", "--no-truncate-cmdline", "--output=json", "--ancestors", "--children",
        "--descendants", "--threads", "--open-files", "--network", "--env", "--environment", "--maps",
        "--limits", "--cgroup", "--affinity", "--perf", "--sample=1", "--watch", "--iterations=1", "--count=1", "--io", "--mem",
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
            error.str("");
            const bool unknown = !parseCommand(args); // The help command ignores following words.
            const auto message = error.str();
            const bool suggested = message.contains(" " + name + " ") || message.contains(" " + name + "?");
            args.back() = option;
            if (name == "--iterations") args.emplace_back("--watch");
            const bool accepted = parseCommand(args).has_value();
            EXPECT_EQ(suggested, unknown && accepted) << option << " " << message;
        }
    }
}

TEST_F(OptionValueTest, ReportCommandsSuggestJsonAndNdjson) {
    constexpr std::string_view hint = "Omit --output for text. Use --output json or --output ndjson.";
    for (const std::string command : {"top", "system", "summary"}) {
        for (const std::string format : {"table", "csv", "vertical", "tree", "text"}) {
            expectRejection({command, "-o", format},
                            {std::format("-o {} cannot be used with the '{}' command.", format, command), hint});
        }
        expectRejection({command, "--watch", "-o", "json"},
                        {"--watch cannot be combined with --output json", "Use --output ndjson"});
        expectRejection({command, "--output=csv", "--watch"}, {"--output csv", hint, "Only ndjson works with --watch."});
    }
}

TEST_F(OptionValueTest, RepeatedCpuRangesYieldSortedUniqueIndices) {
    constexpr int repeats = 100;
    std::string cpus = "1023";
    for (int i = 0; i < repeats; ++i) {
        cpus += ",2-4,0-3";
    }
    const auto parsed = parseCommand({"affinity", "1", cpus});
    ASSERT_TRUE(parsed);
    EXPECT_EQ(parsed->affinityCpus, (std::vector<int>{0, 1, 2, 3, 4, 1023}));
    for (const std::string outside : {"1024", "0-1024", "0,-1"}) {
        expectRejection({"affinity", "1", outside}, {"Invalid CPU list '" + outside, "at most 1023"});
    }
}
