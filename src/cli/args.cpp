// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/args.h"
#include "cli/output.h"
#include "utils/string.h"
#include <iostream>
#include <algorithm>
#include <vector>
#include <array>
#include <bitset>
#include <limits>
#include <ranges>
#include <regex>
#include <sched.h>
#include <csignal>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace process_analyzer {

namespace {
    constexpr std::string_view listingCommands = " list name user ";
    constexpr std::string_view filterCommands = " list name user top summary ";
    constexpr std::string_view inspectionCommands = " show pid ";
    constexpr std::string_view processOutputCommands = " list name user show pid ";
    constexpr std::string_view columnCommands = " list name user show pid top ";
    constexpr std::string_view watchCommands = " system top summary ";

    struct OptionScope {
        std::string_view name;
        std::string_view commands;
        // The long name of a filter, which is allowed once.
        std::string_view filter = {}; // NOLINT(readability-redundant-member-init) -- GCC wants it for entries without a filter
        // Where a flag or a text goes. The other options have a branch in parseCommandLine().
        bool ParsedArguments::*flag = nullptr;
        std::optional<std::string> ParsedArguments::*text = nullptr;
    };

    constexpr auto optionScopes = std::to_array<OptionScope>({
        {.name = "--pid", .commands = " list name user show pid top summary ", .filter = "--pid"},
        {.name = "-p", .commands = " list name user show pid top summary ", .filter = "--pid"},
        {.name = "--name", .commands = filterCommands, .filter = "--name", .text = &ParsedArguments::name},
        {.name = "--user", .commands = filterCommands, .filter = "--user", .text = &ParsedArguments::user},
        {.name = "-u", .commands = filterCommands, .filter = "--user", .text = &ParsedArguments::user},
        {.name = "--state", .commands = filterCommands, .filter = "--state"},
        {.name = "-s", .commands = filterCommands, .filter = "--state"},
        {.name = "--subtree", .commands = filterCommands, .filter = "--subtree"},
        {.name = "--ppid", .commands = filterCommands, .filter = "--ppid"},
        {.name = "--uid", .commands = filterCommands, .filter = "--uid"},
        {.name = "--min-rss", .commands = filterCommands, .filter = "--min-rss"},
        {.name = "--max-rss", .commands = filterCommands, .filter = "--max-rss"},
        {.name = "--min-threads", .commands = filterCommands, .filter = "--min-threads"},
        {.name = "--max-threads", .commands = filterCommands, .filter = "--max-threads"},
        {.name = "--cmdline", .commands = filterCommands, .filter = "--cmdline",
         .text = &ParsedArguments::cmdlineFilter},
        {.name = "--exec-path", .commands = filterCommands, .filter = "--exec-path",
         .text = &ParsedArguments::executablePathFilter},
        {.name = "--cwd", .commands = filterCommands, .filter = "--cwd",
         .text = &ParsedArguments::cwdFilter},
        {.name = "--open-file", .commands = filterCommands, .filter = "--open-file",
         .text = &ParsedArguments::openFileFilter},
        {.name = "--name-regex", .commands = filterCommands, .filter = "--name-regex",
         .text = &ParsedArguments::nameRegexPattern},
        {.name = "--cmdline-regex", .commands = filterCommands, .filter = "--cmdline-regex",
         .text = &ParsedArguments::cmdlineRegexPattern},
        {.name = "--exec-path-regex", .commands = filterCommands, .filter = "--exec-path-regex",
         .text = &ParsedArguments::executablePathRegexPattern},
        {.name = "--cwd-regex", .commands = filterCommands, .filter = "--cwd-regex",
         .text = &ParsedArguments::cwdRegexPattern},
        {.name = "--open-file-regex", .commands = filterCommands, .filter = "--open-file-regex",
         .text = &ParsedArguments::openFileRegexPattern},
        {.name = "--min-vm", .commands = filterCommands, .filter = "--min-vm"},
        {.name = "--max-vm", .commands = filterCommands, .filter = "--max-vm"},
        {.name = "--min-priority", .commands = filterCommands, .filter = "--min-priority"},
        {.name = "--max-priority", .commands = filterCommands, .filter = "--max-priority"},
        {.name = "--local-port", .commands = filterCommands, .filter = "--local-port"},
        {.name = "--remote-port", .commands = filterCommands, .filter = "--remote-port"},
        {.name = "--local-addr", .commands = filterCommands, .filter = "--local-addr",
         .text = &ParsedArguments::networkLocalAddrFilter},
        {.name = "--local-addr-regex", .commands = filterCommands, .filter = "--local-addr-regex",
         .text = &ParsedArguments::networkLocalAddrRegexPattern},
        {.name = "--remote-addr", .commands = filterCommands, .filter = "--remote-addr",
         .text = &ParsedArguments::networkRemoteAddrFilter},
        {.name = "--remote-addr-regex", .commands = filterCommands, .filter = "--remote-addr-regex",
         .text = &ParsedArguments::networkRemoteAddrRegexPattern},
        {.name = "--net-protocol", .commands = filterCommands, .filter = "--net-protocol"},
        {.name = "--net-state", .commands = filterCommands, .filter = "--net-state"},
        {.name = "--sort-by", .commands = listingCommands},
        {.name = "--sort-order", .commands = listingCommands},
        {.name = "--brief", .commands = listingCommands, .flag = &ParsedArguments::briefMode},
        {.name = "-b", .commands = listingCommands, .flag = &ParsedArguments::briefMode},
        {.name = "--columns", .commands = columnCommands},
        {.name = "--field", .commands = processOutputCommands},
        {.name = "--no-truncate-cmdline", .commands = columnCommands, .flag = &ParsedArguments::noTruncateCmdline},
        {.name = "--output", .commands = " list name user show pid top system summary "},
        {.name = "-o", .commands = " list name user show pid top system summary "},
        {.name = "--ancestors", .commands = inspectionCommands, .flag = &ParsedArguments::showAncestors},
        {.name = "--children", .commands = inspectionCommands, .flag = &ParsedArguments::showChildren},
        {.name = "--descendants", .commands = inspectionCommands, .flag = &ParsedArguments::showDescendants},
        {.name = "--threads", .commands = inspectionCommands, .flag = &ParsedArguments::showThreads},
        {.name = "--open-files", .commands = inspectionCommands, .flag = &ParsedArguments::showOpenFiles},
        {.name = "--network", .commands = inspectionCommands, .flag = &ParsedArguments::showNetworkConnections},
        {.name = "--env", .commands = inspectionCommands, .flag = &ParsedArguments::showEnv},
        {.name = "--environment", .commands = inspectionCommands, .flag = &ParsedArguments::showEnv},
        {.name = "--maps", .commands = inspectionCommands, .flag = &ParsedArguments::showMemoryMaps},
        {.name = "--limits", .commands = inspectionCommands, .flag = &ParsedArguments::showLimits},
        {.name = "--cgroup", .commands = inspectionCommands, .flag = &ParsedArguments::showCgroupInfo},
        {.name = "--affinity", .commands = inspectionCommands, .flag = &ParsedArguments::showAffinity},
        {.name = "--perf", .commands = inspectionCommands},
        {.name = "--sample", .commands = " system top "},
        {.name = "--watch", .commands = watchCommands},
        {.name = "--iterations", .commands = watchCommands},
        {.name = "--count", .commands = " list name user top "},
        {.name = "--io", .commands = " top ", .flag = &ParsedArguments::topByIo},
        {.name = "--mem", .commands = " top ", .flag = &ParsedArguments::topByMem},
    });

    auto findOptionScope(std::string_view option) {
        return std::ranges::find_if(optionScopes, [option](const auto& entry) {
            return entry.name == option;
        });
    }

    bool isHelpOption(std::string_view option) {
        return option == "--help" || option == "-h";
    }

    bool isVersionOption(std::string_view option) {
        return option == "--version" || option == "-V";
    }

    std::size_t optionEquals(std::string_view arg) {
        return arg.starts_with("--") ? arg.find('=') : std::string_view::npos;
    }

    constexpr auto networkProtocols = std::to_array<std::string_view>({"TCP", "UDP", "TCP6", "UDP6"});
    constexpr auto networkStates = std::to_array<std::string_view>({
        "ESTABLISHED", "SYN_SENT", "SYN_RECV", "FIN_WAIT1", "FIN_WAIT2", "TIME_WAIT",
        "CLOSE", "CLOSE_WAIT", "LAST_ACK", "LISTEN", "CLOSING", "UNKNOWN", "UNCONN",
    });

    constexpr auto sortSpecs = std::to_array<SortFieldSpec>({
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

    std::optional<ProcessSortField> stringToProcessSortField(std::string_view s) {
        const std::string lowerS = utils::toLower(s);
        const auto spec = std::ranges::find(sortSpecs, lowerS, &SortFieldSpec::name);
        return spec != sortSpecs.end() ? std::optional{spec->field} : std::nullopt;
    }

    // Prints the start of a line and the names behind it, in lines as wide as the rest of the help text.
    void printNames(std::string line, const auto& names, std::string_view end) {
        constexpr std::size_t indentWidth = 27;
        constexpr std::size_t maxWidth = 97;
        bool first = true;
        for (const std::string_view name : names) {
            if (!first) {
                line += ',';
                if (line.size() + name.size() + 2 > maxWidth) {
                    std::cout << line << '\n';
                    line.assign(indentWidth - 1, ' ');
                }
                line += ' ';
            }
            first = false;
            line += name;
        }
        std::cout << line << end;
    }

    void reportUnknownOption(std::string_view word, std::string_view arg, std::string_view paddedCommand,
                             const std::unordered_set<std::string_view>& seenFilters) {
        std::cerr << "Error: Unknown option '" << word << "'.";
        std::string_view before = " Did you mean ";
        const auto suggest = [&](std::string_view name) {
            if (arg.size() <= 2 || !name.starts_with(arg)) return;
            std::cerr << before << name;
            before = " or ";
        };
        suggest("--help");
        suggest("--version");
        for (const auto& scope : optionScopes) {
            if (scope.commands.contains(paddedCommand) && !seenFilters.contains(scope.filter)) {
                suggest(scope.name);
            }
        }
        std::cerr << (before == " or " ? "?\n" : "\n");
    }

    // An optional number still belongs to its option when it has a fraction, a unit, or too many digits.
    bool isNumericArgument(std::string_view value) {
        const auto trimmed = utils::trim(value);
        size_t start = trimmed.starts_with('+') || trimmed.starts_with('-') ? 1 : 0;
        if (start < trimmed.size() && trimmed[start] == '.') ++start;
        return start < trimmed.size() && trimmed[start] >= '0' && trimmed[start] <= '9';
    }

    bool looksLikeOption(std::string_view value) {
        return value.size() > 1 && value.starts_with('-') && !isNumericArgument(value);
    }

    template <typename T = int>
    std::optional<T> parseIntWithinRange(std::string_view value) {
        const auto parsed = utils::toLong(value);
        if (!parsed || !std::in_range<T>(*parsed)) {
            return std::nullopt;
        }
        return static_cast<T>(*parsed);
    }

    // Resolve a signal spec for the `signal` command: either a number (0 = an
    // existence probe, through SIGRTMAX) or a case-insensitive name with an
    // optional "SIG" prefix (e.g. TERM, SIGTERM, term). Returns nullopt when the
    // spec is neither a known name nor an in-range number.
    std::optional<int> resolveSignal(std::string_view spec) {
        if (auto num = parseIntWithinRange(spec)) {
            constexpr int kMinSignal = 0;
            constexpr int kMaxSignal = 64; // SIGRTMAX on Linux
            if (*num < kMinSignal || *num > kMaxSignal) {
                return std::nullopt;
            }
            return num;
        }
        std::string name = utils::toLower(spec);
        if (name.starts_with("sig")) {
            name = name.substr(3);
        }
        static const std::unordered_map<std::string, int> kSignalNames = {
            {"hup", SIGHUP},   {"int", SIGINT},   {"quit", SIGQUIT}, {"ill", SIGILL},
            {"trap", SIGTRAP}, {"abrt", SIGABRT}, {"bus", SIGBUS},   {"fpe", SIGFPE},
            {"kill", SIGKILL}, {"usr1", SIGUSR1}, {"segv", SIGSEGV}, {"usr2", SIGUSR2},
            {"pipe", SIGPIPE}, {"alrm", SIGALRM}, {"term", SIGTERM}, {"chld", SIGCHLD},
            {"cont", SIGCONT}, {"stop", SIGSTOP}, {"tstp", SIGTSTP}, {"ttin", SIGTTIN},
            {"ttou", SIGTTOU}, {"winch", SIGWINCH},
            {"urg", SIGURG},   {"xcpu", SIGXCPU}, {"xfsz", SIGXFSZ}, {"vtalrm", SIGVTALRM},
            {"prof", SIGPROF}, {"io", SIGIO},     {"poll", SIGIO},   {"pwr", SIGPWR},
            {"sys", SIGSYS},
#ifdef SIGSTKFLT
            {"stkflt", SIGSTKFLT},
#endif
        };
        if (auto it = kSignalNames.find(name); it != kSignalNames.end()) {
            return it->second;
        }
        return std::nullopt;
    }

    // Parse a CPU list for the `affinity` command: comma-separated indices and
    // inclusive a-b ranges (e.g. "0,2-3,5"). Returns a sorted, de-duplicated set,
    // or nullopt for an empty token, a reversed range, or an out-of-range index.
    std::optional<std::vector<int>> parseCpuList(std::string_view spec) {
        constexpr int kMinCpu = 0;
        constexpr int kMaxCpu = CPU_SETSIZE - 1;
        std::bitset<kMaxCpu + 1> selected;
        std::size_t start = 0;
        while (true) {
            const std::size_t comma = spec.find(',', start);
            const std::string_view token =
                spec.substr(start, comma == std::string_view::npos ? std::string_view::npos
                                                                   : comma - start);
            if (token.empty()) {
                return std::nullopt;
            }
            if (const std::size_t dash = token.find('-'); dash == std::string_view::npos) {
                const auto num = parseIntWithinRange(token);
                if (!num || *num < kMinCpu || *num > kMaxCpu) {
                    return std::nullopt;
                }
                selected.set(static_cast<std::size_t>(*num));
            } else {
                const auto lo = parseIntWithinRange(token.substr(0, dash));
                const auto hi = parseIntWithinRange(token.substr(dash + 1));
                if (!lo || !hi || *lo < kMinCpu || *hi > kMaxCpu || *lo > *hi) {
                    return std::nullopt;
                }
                for (int cpu = *lo; cpu <= *hi; ++cpu) {
                    selected.set(static_cast<std::size_t>(cpu));
                }
            }
            if (comma == std::string_view::npos) {
                break;
            }
            start = comma + 1;
        }
        std::vector<int> cpus;
        cpus.reserve(selected.count());
        for (int cpu = kMinCpu; cpu <= kMaxCpu; ++cpu) {
            if (selected.test(static_cast<std::size_t>(cpu))) {
                cpus.push_back(cpu);
            }
        }
        return cpus;
    }

    bool readPid(ParsedArguments& args, std::optional<std::string_view> value) {
        if (!value) return false;
        const bool list = value->contains(',');
        if (list && !filterCommands.contains(" " + args.command + " ")) {
            std::cerr << "Error: '" << args.command << "' takes only one PID, got '" << *value << "'.\n";
            return false;
        }
        for (const auto& part : utils::split(*value, ',')) {
            const auto pid = parseIntWithinRange(part);
            if (!pid || *pid <= 0 || (list && utils::trim(part) != part)) {
                std::cerr << "Error: Invalid PID '" << part << "'.\n";
                return false;
            }
            if (list) args.pids.insert(*pid);
            else args.pid = pid;
        }
        if (args.pids.size() == 1) {
            args.pid = *args.pids.begin();
            args.pids.clear();
        }
        return true;
    }

    bool readStates(ParsedArguments& args, std::optional<std::string_view> value) {
        if (!value) return false;
        constexpr std::string_view validStates = "RSDTtZXxKWPI";
        for (const auto& part : utils::split(*value, ',')) {
            const auto state = part == "t" ? part : utils::toUpper(part);
            if (state.size() != 1 || !validStates.contains(state)) {
                std::cerr << "Error: Invalid state '" << part
                          << "'. Use R, S, D, T, t, Z, X, x, K, W, P, or I.\n";
                return false;
            }
            args.states.insert(state.front());
        }
        if (args.states.size() == 1) {
            args.stateFilter = *args.states.begin();
            args.states.clear();
        }
        return true;
    }

    bool readColumns(ParsedArguments& args, std::optional<std::string_view> value) {
        if (!value) return false;
        args.selectedColumns = utils::split(*value, ',');
        for (auto column = args.selectedColumns.begin(); column != args.selectedColumns.end(); ++column) {
            *column = utils::toLower(utils::trim(*column));
            if (!isColumn(*column)) {
                std::cerr << "Error: Invalid column '" << *column << "'.\n";
                return false;
            }
            if (std::ranges::find(args.selectedColumns.begin(), column, *column) != column) {
                std::cerr << "Error: Duplicate column '" << *column << "' in --columns for the '"
                          << args.command << "' command.\n";
                return false;
            }
        }
        return true;
    }

    bool readUid(ParsedArguments& args, std::optional<std::string_view> value) {
        if (!value) return false;
        const std::string trimmed = utils::trim(*value);
        std::string_view digits = trimmed;
        // Keep the numeric spellings previously accepted for non-negative UIDs.
        if (digits.starts_with('+') ||
            (digits.starts_with('-') && digits.find_first_not_of('0', 1) == std::string_view::npos)) {
            digits.remove_prefix(1);
        }
        args.uidFilter = utils::parseInteger<uint32_t>(digits);
        if (!args.uidFilter || *args.uidFilter == std::numeric_limits<uint32_t>::max()) {
            std::cerr << "Error: Invalid UID '" << *value << "'. Use 0-4294967294.\n";
            return false;
        }
        return true;
    }

    bool readNetworkName(ParsedArguments& args, std::string_view option, std::optional<std::string_view> value) {
        if (!value) return false;
        const bool isProtocol = option == "--net-protocol";
        const auto validValues = isProtocol ? std::span<const std::string_view>{networkProtocols}
                                            : std::span<const std::string_view>{networkStates};
        auto normalized = utils::toUpper(*value);
        if (isProtocol && value->contains(',')) {
            const auto parts = utils::split(normalized, ',');
            const std::set<std::string> protocols(parts.begin(), parts.end());
            normalized = utils::join({protocols.begin(), protocols.end()}, ",");
            constexpr auto lists = std::to_array<std::string_view>({
                "TCP,TCP6", "UDP,UDP6", "TCP,UDP", "TCP6,UDP6", "TCP,TCP6,UDP,UDP6",
            });
            if (!std::ranges::contains(lists, normalized) && !std::ranges::contains(networkProtocols, normalized)) {
                std::cerr << "Error: Invalid value for --net-protocol '" << *value
                          << "'. Combine TCP,TCP6 or UDP,UDP6 (same type), TCP,UDP or TCP6,UDP6 (same family),"
                             " or all four. Use commas without spaces.\n";
                return false;
            }
        } else if (!std::ranges::contains(validValues, normalized)) {
            std::cerr << "Error: Invalid value for " << option << " '" << *value << "'. Valid values:";
            for (const auto valid : validValues) {
                std::cerr << ' ' << valid;
            }
            std::cerr << '\n';
            return false;
        }
        (isProtocol ? args.networkProtocol : args.networkState) = std::move(normalized);
        return true;
    }

    bool readCommandOperands(ParsedArguments& args, std::span<char* const>& cliArgs,
                             std::unordered_set<std::string_view>& seenFilters) {
        if (cliArgs.empty() || std::string_view(cliArgs.front()).starts_with('-')) {
            args.command = "list";
            return true;
        }

        const std::string_view command = cliArgs.front();
        cliArgs = cliArgs.subspan(1);
        if (command == "help") {
            args.showHelp = true;
            return true;
        }
        const bool hasTwoOperands = command == "signal" || command == "renice" || command == "affinity";
        const bool hasPidOperand = command == "pid" || hasTwoOperands;
        const bool hasTextOperand = command == "name" || command == "user";
        if (!hasPidOperand && !hasTextOperand && command != "list" && command != "show" && command != "system" &&
            command != "top" && command != "summary") {
            std::cerr << "Error: Unknown command '" << command << "'.\n";
            return false;
        }
        args.command = command;
        const auto isImmediateOption = [&](std::string_view word) {
            if (isHelpOption(word)) {
                args.showHelp = true;
                return true;
            }
            if (isVersionOption(word)) {
                args.showVersion = true;
                return true;
            }
            return false;
        };
        if ((!cliArgs.empty() && isImmediateOption(cliArgs.front())) ||
            (hasTwoOperands && cliArgs.size() > 1 && isImmediateOption(cliArgs[1]))) {
            return true;
        }

        const auto readOperand = [&](std::string_view requirement) -> std::optional<std::string_view> {
            if (cliArgs.empty()) {
                std::cerr << "Error: '" << command << "' command requires a " << requirement << ".\n";
                return std::nullopt;
            }
            const std::string_view operand = cliArgs.front();
            cliArgs = cliArgs.subspan(1);
            return operand;
        };

        const bool hasPositionalShowPid =
            command == "show" && !cliArgs.empty() &&
            (!std::string_view(cliArgs.front()).starts_with('-') || isNumericArgument(cliArgs.front()));
        if (hasPidOperand || hasPositionalShowPid) {
            if (!readPid(args, readOperand("PID value"))) return false;
            if (command == "pid" || command == "show") seenFilters.insert("--pid");
        }
        if (hasTextOperand) {
            const auto value = readOperand(command == "name" ? "process name" : "username");
            if (!value) return false;
            if (value->starts_with('-')) {
                std::cerr << "Error: Expected a value for '" << command << "', got '"
                          << *value << "'. Use list --brief --" << command << " TEXT.\n";
                return false;
            }
            (command == "name" ? args.name : args.user) = *value;
            seenFilters.insert(command == "name" ? "--name" : "--user");
        } else if (command == "signal") {
            const auto value = readOperand("signal name or number");
            if (!value) return false;
            args.signalNumber = resolveSignal(*value);
            if (!args.signalNumber) {
                std::cerr << "Error: Invalid signal '" << *value << "'.\n";
                return false;
            }
        } else if (command == "renice") {
            const auto value = readOperand("nice value (-20..19)");
            if (!value) return false;
            constexpr int kMinNice = -20;
            constexpr int kMaxNice = 19;
            const auto nice = parseIntWithinRange(*value);
            if (!nice || *nice < kMinNice || *nice > kMaxNice) {
                std::cerr << "Error: Invalid nice value '" << *value << "' (expected -20..19).\n";
                return false;
            }
            args.niceValue = nice;
        } else if (command == "affinity") {
            const auto value = readOperand("CPU list (e.g. 0,2-3)");
            if (!value) return false;
            args.affinityCpus = parseCpuList(*value);
            if (!args.affinityCpus) {
                std::cerr << "Error: Invalid CPU list '" << *value
                          << "' (expected indices/ranges like 0,2-3, at most " << CPU_SETSIZE - 1 << ").\n";
                return false;
            }
        }
        return true;
    }

    bool validateOptions(const ParsedArguments& args, std::string_view inspectionOption) {
        if (args.command == "show" && !args.pid.has_value()) {
            std::cerr << "Error: 'show' command requires a PID (use 'show <pid>' or 'show --pid <pid>').\n";
            return false;
        }
        if (args.topByMem && (args.topByIo || args.sampleDurationMs)) {
            std::cerr << "Error: " << (args.topByIo ? "--io" : "--sample")
                      << " and --mem cannot be combined for the 'top' command.\n";
            return false;
        }
        if (args.iterations && !args.watchIntervalSeconds) {
            std::cerr << "Error: --iterations requires --watch for the '" << args.command << "' command.\n";
            return false;
        }
        if (args.watchIntervalSeconds && args.outputFormat == "json") {
            std::cerr << "Error: --watch cannot be combined with --output json for the '"
                      << args.command << "' command. Use --output ndjson instead.\n";
            return false;
        }
        if (args.singleField && (args.outputFormat || !args.selectedColumns.empty())) {
            std::cerr << "Error: --field cannot be combined with " << (args.outputFormat ? "--output" : "--columns")
                      << " for the '" << args.command << "' command.\n";
            return false;
        }
        if (!args.selectedColumns.empty() &&
            (args.outputFormat == "vertical" ||
             (args.outputFormat == "tree" && !listingCommands.contains(" " + args.command + " ")))) {
            std::cerr << "Error: --columns cannot be combined with --output " << *args.outputFormat
                      << " for the '" << args.command << "' command. Use --output table to select columns.\n";
            return false;
        }
        if (!inspectionOption.empty()) {
            std::string conflict;
            if (args.outputFormat && *args.outputFormat != "vertical") {
                conflict = "--output " + *args.outputFormat;
            } else if (args.singleField) {
                conflict = "--field";
            } else if (!args.selectedColumns.empty()) {
                conflict = "--columns";
            }
            if (!conflict.empty()) {
                std::cerr << "Error: " << inspectionOption << " cannot be combined with " << conflict
                          << " for the '" << args.command << "' command.\n";
                return false;
            }
        }

        return true;
    }

    // Rewrites a valid pattern for a search that only asks whether there is a match. The prefix checks all start
    // positions of an alternative in one pass. It is left out for an alternative that can only match at the start
    // of the text, and for one with a lookahead that
    // - has a repetition, no other one before it and more to match behind it: it would run at every position up to
    //   the end of the match,
    // - has an anchor: libstdc++ can take the start of the lookahead for the start of the text.
    std::string searchPattern(const std::string& pattern) {
        // An escape, a character class, the start of a lookahead or one other character.
        static const std::regex tokens(R"(\\c?[\s\S]|\[(?:\\c?[\s\S]|\[([.:=])[\s\S]*?\1\]|[^\]\\])*\]|\(\?[=!]|[\s\S])");
        const std::string marked = pattern + '|'; // Ends the last alternative. A valid pattern cannot swallow it.
        std::string result; // the alternatives without the prefix
        std::string onePass;
        std::string alternative;
        std::string open; // '(' for each open group, '?' for each open lookahead
        bool omitPrefix = false;
        bool repeated = false;
        bool longLookahead = false;
        for (std::sregex_token_iterator it(marked.begin(), marked.end(), tokens), end; it != end; ++it) {
            const std::string token = *it;
            if (token == "|" && open.empty()) {
                (omitPrefix || alternative.starts_with('^') ? result : onePass) += '|' + alternative;
                alternative.clear();
                omitPrefix = repeated = longLookahead = false;
                continue;
            }
            const bool repetition = token == "*" || token == "+" || token == "{";
            if (token.starts_with('(')) {
                open += token == "(" ? '(' : '?';
            } else if (token == ")") {
                open.pop_back();
            } else if (!open.contains('?')) {
                repeated |= repetition;
                omitPrefix |= longLookahead;
            } else {
                omitPrefix |= token == "^" || token == R"(\b)" || token == R"(\B)";
                longLookahead |= repetition && !repeated;
            }
            alternative += token;
        }
        if (!onePass.empty()) result += R"(|^[\s\S]*?(?:)" + onePass.substr(1) + ')';
        return result.substr(1);
    }
}

std::optional<std::regex> compileFilterRegex(const std::string& pattern) {
    std::optional<std::regex> regex;
    try {
        // First the pattern by itself, so that the group cannot complete a broken one like "a)(b".
        regex = std::regex(pattern);
        return std::regex(searchPattern(pattern), std::regex::ECMAScript | std::regex_constants::__polynomial);
    } catch (const std::regex_error&) {
        // Empty for a broken pattern. Only the second matcher refuses back-references; they keep the plain pattern.
        return regex;
    }
}

void noteOptionsTakenAsText(const ParsedArguments& args, std::ostream& notes) {
    for (const auto& scope : optionScopes) {
        if (!scope.text || scope.name != scope.filter || !(args.*scope.text)) continue; // -u is --user again
        const std::string_view text = *(args.*scope.text);
        const auto option = text.substr(0, optionEquals(text));
        if (isHelpOption(option) || isVersionOption(option) || findOptionScope(option) != optionScopes.end()) {
            notes << "Note: '" << text << "' was taken as the text of " << scope.name << ".\n";
        }
    }
}

std::span<const SortFieldSpec> sortFieldSpecs() {
    return sortSpecs;
}

void printUsage() {
    std::cout << "Usage: processAnalyzer [command] [options]\n"
              << "Commands:\n"
              << "  list                     List readable processes (default command)\n"
              << "  show <pid>               Show detailed information for one process (also show --pid <pid>)\n"
              << "  pid <pid>                Alias for 'show <pid>'\n"
              << "  name <process_name>      Match part of a process name, ignoring ASCII case\n"
              << "  user <username>          Search processes by user\n"
              << "  system                   Display system-wide information and statistics\n"
              << "  top                      Show processes ranked by live CPU, memory, or disk I/O\n"
              << "  signal <pid> <signal>    Send a signal to a process (name or number, e.g. TERM, KILL, 9)\n"
              << "  renice <pid> <nice>      Set the main thread's nice value (-20..19; lower is higher priority)\n"
              << "  affinity <pid> <cpus>    Set the main thread's CPU affinity (indices/ranges, e.g. 0,2-3)\n"
              << "  summary                  Count readable processes by state and report zombie and thread totals\n"
              << "                           Sum RSS and VM. RSS can count shared pages more than once.\n"
              << "  help                     Show this help message\n"
              << "\nA long option can also take its value as --option=VALUE.\n"
              << "\nTop command options:\n"
              << "  --count <N>              Limit the ranking to the top N processes (default 15)\n"
              << "  --io                     Rank by disk I/O and show CPU% from the same sample\n"
              << "  --mem                    Rank by resident memory without sampling. Excludes --io and --sample.\n"
              << "  --output json            Emit the ranking as a JSON array\n"
              << "  --output ndjson          Write one JSON object per process with report_time in UTC.\n"
              << "\nGeneral options:\n"
              << "  -h, --help               Show this help message\n"
              << "  -V, --version            Show the program version\n"
              << "  --sample <MS>            Sample for MS milliseconds (default 500 for top, 200 for system)\n"
              << "                           Use whole milliseconds from 1 to 2147483647. Excludes --mem.\n"
              << "  --watch [SECONDS]        Refresh system, top or summary every SECONDS (whole seconds, default 2)\n"
              << "                           Use --output ndjson for a stream. Cannot use --output json.\n"
              << "  --iterations <N>         Stop --watch after N reports, including empty ones (N at least 1)\n"
              << "  -p, --pid <pid,...>      Select positive PIDs for list, name, user, top and summary.\n"
              << "                           Use commas without spaces. For show, give one PID.\n"
              << "\nListing options for list, name and user:\n";
    printNames("  --sort-by <field>        Sort processes by a specific field (",
               sortSpecs | std::views::transform(&SortFieldSpec::name), ")\n");
    std::cout << "  --sort-order <asc|desc>  Sort order (ascending or descending, default: asc)\n"
              << "  --count <N>              Keep the first N matches after sorting (default: all)\n"
              << "  -b, --brief              Use the short set of columns for list (name and user use it already)\n"
              << "\nColumn options for list, name, user, show, pid and top:\n"
              << "  --columns <col1,col2,...> Select specific columns to display\n"
              << "                           Use distinct columns with table, csv, json, or ndjson.\n"
              << "                           For list, name and user, tree also accepts columns.\n"
              << "                           The indented name always comes last. Vertical uses fixed fields.\n"
              << "                           In top, they take the place of the name.\n";
    printNames("                           Valid: ", columnNames(), "\n");
    std::cout << "  --no-truncate-cmdline    Show the entire recorded command line (up to 128 KiB) in the\n"
              << "                           cmdline table column. In trees, append it after the name.\n"
              << "                           Searches and sorts use the same text.\n"
              << "\nOutput options for list, name, user, show and pid:\n"
              << "  -o, --output <format>    Output format (table, vertical, csv, json, ndjson, tree)\n"
              << "                           Each value must name a listed format. The last value counts.\n"
              << "                           For top, system, and summary, use json or ndjson.\n"
              << "                           system and summary write one object per report with report_time.\n"
              << "  --field <NAME>           Print one raw column without a header or quoting.\n"
              << "                           Use without --output or --columns. Text can contain line breaks.\n"
              << "                           Use --output ndjson for one record per process.\n"
              << "\nInspection options for show and pid (default report or --output vertical):\n"
              << "  --ancestors              Show visible ancestors, starting with the parent\n"
              << "  --children               Show direct child processes\n"
              << "  --descendants            Show the full descendant subtree\n"
              << "  --open-files             Show open files\n"
              << "  --threads                Show threads\n"
              << "  --network                Show TCP and UDP sockets\n"
              << "  --env, --environment     Show the environment variables at program start\n"
              << "  --maps                   Show memory maps\n"
              << "  --limits                 Show resource limits\n"
              << "  --cgroup                 Show cgroup membership\n"
              << "  --affinity               Show CPU affinity mask\n"
              << "  --perf [ms]              Show sampled CPU and disk I/O usage (default 200 ms)\n"
              << "\nProcess filters for list, name, user, top and summary:\n"
              << "  --name <name>            Match part of a process name, ignoring ASCII case (not for name)\n"
              << "  -u, --user <username>    Filter processes by username or user ID (not for user)\n"
              << "  -s, --state <char,...>   Match any state, e.g. R,D or T,t (commas without spaces)\n"
              << "  --subtree <pid>          Select a process and all its descendants. Other filters still apply.\n"
              << "  --ppid <ppid>            Filter processes by Parent Process ID\n"
              << "  --uid <N>                Filter processes by numeric User ID\n"
              << "  --min-rss <KB>           Filter processes with RSS >= KB\n"
              << "  --max-rss <KB>           Filter processes with RSS <= KB\n"
              << "  --min-threads <N>        Filter processes with thread count >= N\n"
              << "  --max-threads <N>        Filter processes with thread count <= N\n"
              << "  --cmdline <text>         Filter processes by command-line substring\n"
              << "  --exec-path <text>       Filter processes by executable path (contains)\n"
              << "  --cwd <text>             Filter by working directory (substring)\n"
              << "  --open-file <text>       Filter by open file target (substring)\n"
              << "  --name-regex <pattern>   Filter processes by name (regular expression)\n"
              << "  --cmdline-regex <pattern> Filter processes by command line (regular expression)\n"
              << "  --exec-path-regex <pattern> Filter processes by executable path (regular expression)\n"
              << "  --cwd-regex <pattern>    Filter by working directory (regular expression)\n"
              << "  --open-file-regex <pattern> Filter by open file target (regular expression)\n"
              << "  --min-vm <KB>            Filter processes with virtual memory >= KB\n"
              << "  --max-vm <KB>            Filter processes with virtual memory <= KB\n"
              << "  --min-priority <N>       Filter processes with kernel priority >= N\n"
              << "  --max-priority <N>       Filter processes with kernel priority <= N\n"
              << "\nConnection filters for list, name, user, top and summary:\n"
              << "  --local-port <port>      Filter by local port (1-65535)\n"
              << "  --remote-port <port>     Filter by remote port (1-65535)\n"
              << "  --local-addr <text>      Filter by local address (substring)\n"
              << "  --local-addr-regex <pattern> Filter by local address (regular expression)\n"
              << "  --remote-addr <text>     Filter by remote address (substring)\n"
              << "  --remote-addr-regex <pattern> Filter by remote address (regular expression)\n"
              << "  --net-protocol <proto,...>  TCP or UDP (IPv4), TCP6 or UDP6 (IPv6).\n"
              << "                           Combine by type (TCP,TCP6 or UDP,UDP6), by family\n"
              << "                           (TCP,UDP or TCP6,UDP6) or give all four.\n"
              << "  --net-state <state>      Filter by connection state (e.g. LISTEN, ESTABLISHED)\n"
              << std::endl;
}

std::optional<ParsedArguments> parseCommandLine(int argc, std::span<char* const> argv) {
    ParsedArguments args;
    std::span<char* const> cliArgs;
    if (argc > 1) cliArgs = argv.subspan(1, static_cast<std::size_t>(argc - 1));
    std::unordered_set<std::string_view> seenFilters;
    if (!readCommandOperands(args, cliArgs, seenFilters)) return std::nullopt;
    if (args.showHelp || args.showVersion) return args;

    // Match a whole command name in the space-delimited scope lists.
    const std::string paddedCommand = " " + args.command + " ";
    const bool reportCommand = !processOutputCommands.contains(paddedCommand);
    // Keep the original spelling for errors about the final format.
    std::string_view outputOption;
    std::string_view outputValue;
    const auto rejectOutput = [&] {
        if (reportCommand) {
            std::cerr << "Error: " << outputOption << ' ' << (outputValue.empty() ? "''" : outputValue)
                      << " cannot be used with the '" << args.command << "' command. Omit --output for text. "
                      << "Use --output json or --output ndjson. Only ndjson works with --watch.\n";
        } else {
            std::cerr << "Error: Invalid output format '" << outputValue
                      << "'. Use 'csv', 'json', 'ndjson', 'table', 'vertical', or 'tree'.\n";
        }
        return std::nullopt;
    };

    std::string_view inspectionOption;
    for (size_t i = 0; i < cliArgs.size(); ++i) {
        const std::string_view word = cliArgs[i];
        const auto equals = optionEquals(word);
        const auto arg = word.substr(0, equals);
        std::optional<std::string_view> attachedValue;
        if (equals != std::string_view::npos) {
            attachedValue = word.substr(equals + 1);
        }

        if (isHelpOption(arg) || isVersionOption(arg)) {
            if (attachedValue) {
                std::cerr << "Error: " << arg << " does not take a value.\n";
                return std::nullopt;
            }
            (isHelpOption(arg) ? args.showHelp : args.showVersion) = true;
            break;
        }
        const auto scope = findOptionScope(arg);
        if (scope == optionScopes.end()) {
            if (word.starts_with('-')) {
                reportUnknownOption(word, arg, paddedCommand, seenFilters);
            } else {
                std::cerr << "Error: Unexpected argument '" << word << "'.\n";
            }
            return std::nullopt;
        }
        if (!scope->commands.contains(paddedCommand)) {
            if (arg == "--network" && filterCommands.contains(paddedCommand)) {
                std::cerr << "Error: --network shows the sockets of one process (show, pid). "
                             "To search for a local port, use --local-port.\n";
            } else {
                std::cerr << "Error: " << arg << " cannot be used with the '" << args.command << "' command.";
                if (arg == "--open-file" && inspectionCommands.contains(paddedCommand)) std::cerr << " Did you mean --open-files?";
                if (arg == "--open-files" && filterCommands.contains(paddedCommand) && !seenFilters.contains("--open-file")) {
                    std::cerr << " Did you mean --open-file?";
                }
                std::cerr << '\n';
            }
            return std::nullopt;
        }
        if (!scope->filter.empty() && !seenFilters.insert(scope->filter).second) {
            std::cerr << "Error: " << scope->filter << " was given more than once.\n";
            return std::nullopt;
        }
        if (scope->commands == inspectionCommands) {
            inspectionOption = arg;
        }

        const auto readValue = [&](std::string_view valueOption, std::string_view requirement = "an argument")
                                   -> std::optional<std::string_view> {
            if (attachedValue) {
                return std::exchange(attachedValue, std::nullopt);
            }
            if (i + 1 >= cliArgs.size()) {
                if (!requirement.empty()) {
                    std::cerr << "Error: " << valueOption << " requires " << requirement << ".\n";
                }
                return std::nullopt;
            }
            const std::string_view next = cliArgs[i + 1];
            if (requirement.empty() && !isNumericArgument(next)) return std::nullopt;
            if (!scope->text && !requirement.empty() && looksLikeOption(next)) {
                std::cerr << "Error: " << valueOption << " needs a value, but '" << next << "' follows.\n";
                return std::nullopt;
            }
            ++i;
            return next;
        };

        constexpr std::string_view memoryArgument = "an argument (KB)";
        constexpr std::string_view memoryHint = "Use whole KB, for example 102400 for 100 MiB.";
        constexpr std::string_view threadsHint = "Use a whole number, 0 or more.";
        constexpr std::string_view priorityHint = "Use a whole number.";
        const auto readLimit = [&]<typename T>(std::optional<T>& limit, std::string_view requirement,
                                               std::string_view hint, T minValue = 0) {
            const auto value = readValue(arg, requirement);
            if (!value) return false;
            limit = parseIntWithinRange<T>(*value);
            if (!limit || *limit < minValue) {
                std::cerr << "Error: Invalid value for " << arg << " '" << *value << "'. " << hint << '\n';
                return false;
            }
            return true;
        };

        if (scope->flag) {
            args.*scope->flag = true;
        } else if (scope->text) {
            const bool pattern = scope->filter.ends_with("-regex");
            auto& text = args.*scope->text;
            text = readValue(scope->filter, pattern ? "a pattern argument" : "an argument");
            if (!text) return std::nullopt;
            if (pattern && !compileFilterRegex(*text)) {
                std::cerr << "Error: invalid regex for " << arg << " '" << *text << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--pid" || arg == "-p") {
            if (!readPid(args, readValue("--pid"))) return std::nullopt;
        } else if (arg == "--state" || arg == "-s") {
            if (!readStates(args, readValue("--state"))) return std::nullopt;
        } else if (arg == "--sort-by") {
            const auto candidate = attachedValue.value_or(i + 1 < cliArgs.size() ? cliArgs[i + 1] : "");
            if (candidate.starts_with('-') && stringToProcessSortField(candidate.substr(1))) {
                std::cerr << "Error: Invalid sort field '" << candidate << "'. For descending order use --sort-by "
                          << candidate.substr(1) << " --sort-order desc.\n";
                return std::nullopt;
            }
            const auto value = readValue("--sort-by");
            if (!value) return std::nullopt;
            args.sortBy = stringToProcessSortField(*value);
            if (!args.sortBy) {
                std::cerr << "Error: Invalid sort field '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--sort-order") {
            const auto value = readValue("--sort-order", "an argument (asc or desc)");
            if (!value) return std::nullopt;
            std::string orderStr = utils::toLower(*value);
            if (orderStr == "asc") {
                args.sortOrder = SortOrder::asc;
            } else if (orderStr == "desc") {
                args.sortOrder = SortOrder::desc;
            } else {
                std::cerr << "Error: Invalid sort order '" << *value << "'. Use 'asc' or 'desc'.\n";
                return std::nullopt;
            }
        } else if (arg == "--columns") {
            if (!readColumns(args, readValue("--columns"))) return std::nullopt;
        } else if (arg == "--field") {
            const auto value = readValue("--field", "a field name");
            if (!value) return std::nullopt;
            std::string field = utils::toLower(utils::trim(*value));
            if (!isColumn(field)) {
                std::cerr << "Error: Invalid field '" << field << "'.\n";
                return std::nullopt;
            }
            args.singleField = field;
        } else if (arg == "--output" || arg == "-o") {
            const auto value = readValue("--output");
            if (!value) return std::nullopt;
            outputOption = arg;
            outputValue = *value;
            auto format = utils::toLower(*value);
            if (format != "csv" && format != "json" && format != "table" &&
                format != "vertical" && format != "tree" && format != "ndjson") {
                return rejectOutput();
            }
            args.outputFormat = std::move(format);
        } else if (arg == "--ppid" || arg == "--subtree") {
            const auto value = readValue(arg);
            if (!value) return std::nullopt;
            const bool subtree = arg == "--subtree";
            auto& pid = subtree ? args.subtreePid : args.ppidFilter;
            pid = parseIntWithinRange(*value);
            if (!pid || *pid < (subtree ? 1 : 0)) {
                std::cerr << "Error: Invalid " << (subtree ? "PID" : "PPID") << " '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--local-port" || arg == "--remote-port") {
            const auto value = readValue(arg, "a port in 1-65535");
            if (!value) return std::nullopt;
            const auto port = parseIntWithinRange<uint16_t>(*value);
            if (!port || *port == 0) {
                std::cerr << "Error: Invalid port '" << *value << "' for " << arg << ". Use 1-65535.\n";
                return std::nullopt;
            }
            (arg == "--local-port" ? args.networkLocalPort : args.networkRemotePort) = port;
        } else if (arg == "--perf" || arg == "--watch" || arg == "--sample") {
            const auto value = readValue(arg, arg == "--sample" ? "a positive integer argument" : "");
            if (arg == "--sample" && !value) return std::nullopt;
            const auto interval = value ? parseIntWithinRange(*value) : std::nullopt;
            if (value && (!interval || *interval <= 0)) {
                const std::string_view unit = arg == "--watch" ? "seconds" : "milliseconds";
                std::cerr << "Error: Invalid value for " << arg << " '" << *value
                          << "'. Use whole " << unit << " from 1 to 2147483647.\n";
                return std::nullopt;
            }
            if (arg == "--perf") {
                args.showPerf = true;
                args.perfDurationMs = interval.value_or(ParsedArguments::kDefaultPerfDurationMs);
            } else if (arg == "--sample") {
                args.sampleDurationMs = interval;
            } else {
                args.watchIntervalSeconds = interval.value_or(ParsedArguments::kDefaultWatchIntervalSeconds);
            }
        } else if (arg == "--count" || arg == "--iterations") {
            auto& limit = arg == "--count" ? args.topCount : args.iterations;
            if (!readLimit(limit, "a positive integer argument", "Use a whole number, 1 or more.", 1)) {
                return std::nullopt;
            }
        } else if (arg == "--uid") {
            if (!readUid(args, readValue("--uid"))) return std::nullopt;
        } else if (arg == "--min-rss") {
            if (!readLimit(args.minRssKb, memoryArgument, memoryHint)) return std::nullopt;
        } else if (arg == "--max-rss") {
            if (!readLimit(args.maxRssKb, memoryArgument, memoryHint)) return std::nullopt;
        } else if (arg == "--min-threads") {
            if (!readLimit(args.minThreads, "an argument", threadsHint)) return std::nullopt;
        } else if (arg == "--max-threads") {
            if (!readLimit(args.maxThreads, "an argument", threadsHint)) return std::nullopt;
        } else if (arg == "--net-protocol" || arg == "--net-state") {
            if (!readNetworkName(args, arg, readValue(arg))) return std::nullopt;
        } else if (arg == "--min-vm") {
            if (!readLimit(args.minVmKb, memoryArgument, memoryHint)) return std::nullopt;
        } else if (arg == "--max-vm") {
            if (!readLimit(args.maxVmKb, memoryArgument, memoryHint)) return std::nullopt;
        } else if (arg == "--min-priority" || arg == "--max-priority") {
            auto& priority = arg == "--min-priority" ? args.minPriority : args.maxPriority;
            if (!readLimit(priority, "an argument", priorityHint, std::numeric_limits<int>::min())) return std::nullopt;
        } else {
            std::cerr << "Error: Unhandled option '" << arg << "'.\n";
            return std::nullopt;
        }
        if (attachedValue) {
            std::cerr << "Error: " << arg << " does not take a value.\n";
            return std::nullopt;
        }
    }

    if (reportCommand && args.outputFormat && args.outputFormat != "json" && args.outputFormat != "ndjson") {
        return rejectOutput();
    }
    if (args.showHelp || args.showVersion) return args;
    if (!validateOptions(args, inspectionOption)) return std::nullopt;
    return args;
}

bool hasStaticProcessFilter(const ParsedArguments& args) {
    // Keep in sync with makeProcessFilter so top applies every static criterion.
    return args.pid || !args.pids.empty() || args.subtreePid || args.name || args.nameRegexPattern ||
           args.cmdlineFilter || args.cmdlineRegexPattern || args.executablePathFilter ||
           args.executablePathRegexPattern || args.cwdFilter || args.cwdRegexPattern ||
           args.user || args.stateFilter || !args.states.empty() ||
           args.uidFilter || args.ppidFilter || args.minRssKb || args.maxRssKb ||
           args.minVmKb || args.maxVmKb || args.minThreads || args.maxThreads ||
           args.minPriority || args.maxPriority;
}

} // namespace process_analyzer
