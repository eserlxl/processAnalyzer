// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/args.h"
#include "utils/string.h"
#include <iostream>
#include <algorithm>
#include <vector>
#include <array>
#include <bitset>
#include <limits>
#include <regex>
#include <sched.h>
#include <csignal>
#include <unordered_map>
#include <utility>

namespace {
    constexpr std::string_view listingCommands = " list name user ";
    constexpr std::string_view filterCommands = " list name user top ";
    constexpr std::string_view inspectionCommands = " show pid ";
    constexpr std::string_view processOutputCommands = " list name user show pid ";

    constexpr auto optionScopes = std::to_array<std::pair<std::string_view, std::string_view>>({
        {"--pid", " list name user show top "}, {"-p", " list name user show top "},
        {"--name", " list user top "}, {"--user", " list name top "}, {"-u", " list name top "},
        {"--state", filterCommands}, {"-s", filterCommands}, {"--ppid", filterCommands},
        {"--uid", filterCommands}, {"--min-rss", filterCommands}, {"--max-rss", filterCommands},
        {"--min-threads", filterCommands}, {"--max-threads", filterCommands},
        {"--cmdline", filterCommands}, {"--exec-path", filterCommands},
        {"--name-regex", filterCommands}, {"--cmdline-regex", filterCommands},
        {"--exec-path-regex", filterCommands}, {"--min-vm", filterCommands}, {"--max-vm", filterCommands},
        {"--min-priority", filterCommands}, {"--max-priority", filterCommands},
        {"--network <port>", listingCommands}, {"--remote-port", listingCommands},
        {"--remote-addr", listingCommands}, {"--remote-addr-regex", listingCommands},
        {"--net-protocol", listingCommands}, {"--net-state", listingCommands},
        {"--sort-by", listingCommands}, {"--sort-order", listingCommands},
        {"--brief", listingCommands}, {"-b", listingCommands},
        {"--columns", processOutputCommands}, {"--field", processOutputCommands},
        {"--no-truncate-cmdline", processOutputCommands},
        {"--output", processOutputCommands}, {"-o", processOutputCommands},
        {"--output json", " list name user show pid top system summary "},
        {"--children", inspectionCommands}, {"--descendants", inspectionCommands},
        {"--threads", inspectionCommands}, {"--open-files", inspectionCommands},
        {"--network", inspectionCommands}, {"--env", inspectionCommands},
        {"--environment", inspectionCommands}, {"--maps", inspectionCommands},
        {"--limits", inspectionCommands}, {"--cgroup", inspectionCommands},
        {"--affinity", inspectionCommands}, {"--perf", inspectionCommands},
        {"--watch", " system top "},
        {"--count", " top "}, {"--io", " top "}, {"--mem", " top "},
    });

    auto findOptionScope(std::string_view option) {
        return std::ranges::find_if(optionScopes, [option](const auto& entry) {
            return entry.first == option;
        });
    }

    bool isHelpOption(std::string_view option) {
        return option == "--help" || option == "-h";
    }

    std::size_t optionEquals(std::string_view arg) {
        return arg.starts_with("--") ? arg.find('=') : std::string_view::npos;
    }

    bool isKnownOption(std::string_view arg) {
        const auto option = arg.substr(0, optionEquals(arg));
        // Value-specific scope entries apply after the value has been parsed.
        return option.starts_with('-') && !option.contains(' ') &&
               (isHelpOption(option) || findOptionScope(option) != optionScopes.end());
    }

    constexpr auto networkProtocols = std::to_array<std::string_view>({"TCP", "UDP", "TCP6", "UDP6"});
    constexpr auto networkStates = std::to_array<std::string_view>({
        "ESTABLISHED", "SYN_SENT", "SYN_RECV", "FIN_WAIT1", "FIN_WAIT2", "TIME_WAIT",
        "CLOSE", "CLOSE_WAIT", "LAST_ACK", "LISTEN", "CLOSING", "UNKNOWN", "UNCONN",
    });

    constexpr std::array<std::string_view, 15> validColumns = {
        "pid", "ppid", "uid", "user", "name", "state", "rss", "vm",
        "threads", "cmdline", "start-time", "elapsed-time",
        "exec-path", "nice", "cwd",
    };

    bool isValidColumn(std::string_view column) {
        return std::ranges::find(validColumns, column) != validColumns.end();
    }

    // Helper to convert string to ProcessSortField
    std::optional<ProcessSortField> stringToProcessSortField(std::string_view s) {
        std::string lowerS = utils::toLower(s);
        if (lowerS == "pid") return ProcessSortField::pid;
        if (lowerS == "ppid") return ProcessSortField::ppid;
        if (lowerS == "uid") return ProcessSortField::uid;
        if (lowerS == "user") return ProcessSortField::user;
        if (lowerS == "name") return ProcessSortField::name;
        if (lowerS == "state") return ProcessSortField::state;
        if (lowerS == "rss") return ProcessSortField::rss;
        if (lowerS == "vm") return ProcessSortField::vmsize;
        if (lowerS == "threads") return ProcessSortField::threads;
        if (lowerS == "start-time") return ProcessSortField::startTime;
        if (lowerS == "cmdline") return ProcessSortField::cmdline;
        if (lowerS == "exec-path") return ProcessSortField::executablePath;
        if (lowerS == "cwd") return ProcessSortField::cwd;
        if (lowerS == "cpu-time") return ProcessSortField::cpuTime;
        if (lowerS == "cpu-user-time") return ProcessSortField::cpuUserTime;
        if (lowerS == "cpu-kernel-time") return ProcessSortField::cpuKernelTime;
        if (lowerS == "io-read") return ProcessSortField::ioReadBytes;
        if (lowerS == "io-write") return ProcessSortField::ioWriteBytes;
        if (lowerS == "priority") return ProcessSortField::priority;
        return std::nullopt;
    }

    // An optional number still belongs to its option when it overflows the parser.
    bool isIntegerArgument(std::string_view value) {
        const auto trimmed = utils::trim(value);
        const size_t start = trimmed.starts_with('+') || trimmed.starts_with('-') ? 1 : 0;
        return start < trimmed.size() && trimmed.find_first_not_of("0123456789", start) == std::string::npos;
    }

    std::optional<int> parseIntWithinRange(std::string_view value) {
        constexpr int base10 = 10;
        const auto parsed = utils::toLong(value, base10);
        if (!parsed) {
            return std::nullopt;
        }
        if (*parsed < std::numeric_limits<int>::min() || *parsed > std::numeric_limits<int>::max()) {
            return std::nullopt;
        }
        return static_cast<int>(*parsed);
    }

    std::optional<uint16_t> parsePort(std::string_view value) {
        constexpr int base10 = 10;
        constexpr long kMaxPort = 65535;
        const auto parsed = utils::toLong(value, base10);
        if (!parsed || *parsed < 1 || *parsed > kMaxPort) {
            return std::nullopt;
        }
        return static_cast<uint16_t>(*parsed);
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
}

std::optional<std::regex> compileFilterRegex(const std::string& pattern) {
    std::optional<std::regex> regex;
    try {
        // First the pattern by itself, so that the group cannot complete a broken one like "a)(b".
        regex = std::regex(pattern);
        // The polynomial matcher of libstdc++ cannot run away on a long text, and the
        // prefix lets it look at every start position in one pass. Behind the prefix,
        // anchors in a lookahead would take the place where it begins for the start of the text.
        const bool lookahead = pattern.contains("(?=") || pattern.contains("(?!");
        regex = std::regex(lookahead ? pattern : R"(^[\s\S]*(?:)" + pattern + ')',
                           std::regex::ECMAScript | std::regex_constants::__polynomial);
    } catch (const std::regex_error& error) {
        // Only that matcher refuses back-references; they keep the plain pattern.
        if (error.code() != std::regex_constants::error_complexity) {
            regex.reset();
        }
    }
    return regex;
}

void printUsage() {
    std::cout << "Usage: processAnalyzer [command] [options]\n"
              << "Commands:\n"
              << "  list                     List readable processes (default command)\n"
              << "  show --pid <pid>         Show detailed information for a specific process\n"
              << "  pid <pid>                Alias for 'show --pid <pid>'\n"
              << "  name <process_name>      Match part of a process name, ignoring ASCII case\n"
              << "  user <username>          Search processes by user\n"
              << "  system                   Display system-wide information and statistics\n"
              << "  top                      Show processes ranked by live CPU, memory, or disk I/O\n"
              << "  signal <pid> <signal>    Send a signal to a process (name or number, e.g. TERM, KILL, 9)\n"
              << "  renice <pid> <nice>      Set the main thread's nice value (-20..19; lower is higher priority)\n"
              << "  affinity <pid> <cpus>    Set the main thread's CPU affinity (indices/ranges, e.g. 0,2-3)\n"
              << "  summary [--output json]  Count readable processes by state and report zombie and thread totals\n"
              << "                           Sum RSS and VM. RSS can count shared pages more than once.\n"
              << "  help                     Show this help message\n"
              << "\nA long option can also take its value as --option=VALUE.\n"
              << "\nTop command options:\n"
              << "  --count <N>              Limit the ranking to the top N processes (default 15)\n"
              << "  --io                     Rank by disk I/O instead of CPU\n"
              << "  --mem                    Rank by resident memory (no sampling delay; excludes --io)\n"
              << "  --output json            Emit the ranking as JSON\n"
              << "\nGeneral options:\n"
              << "  -h, --help               Show this help message\n"
              << "  --watch [SECONDS]        Continuously refresh the system or top command output (default 2s)\n"
              << "                           Cannot be combined with --output json.\n"
              << "  -p, --pid <pid>          Select a positive PID for show or filter list, name, user and top\n"
              << "\nListing options for list, name and user:\n"
              << "  --sort-by <field>        Sort processes by a specific field (pid, ppid, uid, user, name, state,\n"
              << "                           rss, vm, threads, start-time, cmdline, exec-path, cwd,\n"
              << "                           cpu-time, cpu-user-time, cpu-kernel-time, io-read, io-write, priority)\n"
              << "  --sort-order <asc|desc>  Sort order (ascending or descending, default: asc)\n"
              << "  -b, --brief              Use fewer default columns\n"
              << "\nOutput options for list, name, user, show and pid:\n"
              << "  --columns <col1,col2,...> Select specific columns to display\n"
              << "                           Use distinct columns with table, csv, json, or ndjson.\n"
              << "                           Valid: pid, ppid, uid, user, name, state, rss, vm,\n"
              << "                           threads, cmdline, start-time, elapsed-time, exec-path, nice, cwd\n"
              << "  --no-truncate-cmdline    Show full command lines in tables and add them to trees\n"
              << "  -o, --output <format>    Output format (table, vertical, csv, json, ndjson, tree)\n"
              << "                           Top, system, and summary accept only json with --output.\n"
              << "  --field <NAME>           Print one raw column without a header or quoting.\n"
              << "                           Use without --output or --columns. Text can contain line breaks.\n"
              << "                           Use --output ndjson for one record per process.\n"
              << "\nInspection options for show and pid (default report or --output vertical):\n"
              << "  --children               Show direct child processes\n"
              << "  --descendants            Show the full descendant subtree\n"
              << "  --open-files             Show open files\n"
              << "  --threads                Show threads\n"
              << "  --network                Show sockets in the process's network namespace\n"
              << "  --env, --environment     Show environment variables\n"
              << "  --maps                   Show memory maps\n"
              << "  --limits                 Show resource limits\n"
              << "  --cgroup                 Show cgroup membership\n"
              << "  --affinity               Show CPU affinity mask\n"
              << "  --perf [ms]              Show sampled CPU and disk I/O usage (default 200 ms)\n"
              << "\nProcess filters for list, name, user and top:\n"
              << "  --name <name>            Match part of a process name, ignoring ASCII case (list, user, top)\n"
              << "  -u, --user <username>    Filter processes by username (list, name, top)\n"
              << "  -s, --state <char>       Filter processes by state (e.g., 'R', 'S', 'Z')\n"
              << "  --ppid <ppid>            Filter processes by Parent Process ID\n"
              << "  --uid <N>                Filter processes by numeric User ID\n"
              << "  --min-rss <KB>           Filter processes with RSS >= KB\n"
              << "  --max-rss <KB>           Filter processes with RSS <= KB\n"
              << "  --min-threads <N>        Filter processes with thread count >= N\n"
              << "  --max-threads <N>        Filter processes with thread count <= N\n"
              << "  --cmdline <pattern>      Filter processes by command-line substring\n"
              << "  --exec-path <pattern>    Filter processes by executable path (contains)\n"
              << "  --name-regex <pattern>   Filter processes by name (regular expression)\n"
              << "  --cmdline-regex <pattern> Filter processes by command line (regular expression)\n"
              << "  --exec-path-regex <pattern> Filter processes by executable path (regular expression)\n"
              << "  --min-vm <KB>            Filter processes with virtual memory >= KB\n"
              << "  --max-vm <KB>            Filter processes with virtual memory <= KB\n"
              << "  --min-priority <N>       Filter processes with kernel priority >= N\n"
              << "  --max-priority <N>       Filter processes with kernel priority <= N\n"
              << "\nConnection filters for list, name and user:\n"
              << "  --network <port>         Filter by local port (1-65535)\n"
              << "  --remote-port <port>     Filter by remote port (1-65535)\n"
              << "  --remote-addr <pattern>  Filter by remote address (substring)\n"
              << "  --remote-addr-regex <pattern> Filter by remote address (regular expression)\n"
              << "  --net-protocol <proto>   Filter by protocol (TCP, UDP, TCP6, UDP6)\n"
              << "  --net-state <state>      Filter by connection state (e.g. LISTEN, ESTABLISHED)\n"
              << std::endl;
}

std::optional<ParsedArguments> parseCommandLine(int argc, std::span<char* const> argv) {
    ParsedArguments args;
    
    std::vector<std::string> cliArgs;
    for (int i = 1; i < argc; ++i) {
        cliArgs.emplace_back(argv[i]);
    }

    // Determine the command (e.g., "list", "show")
    if (!cliArgs.empty()) {
        std::string potentialCommand = cliArgs[0];
        if (!utils::startsWith(potentialCommand, "-")) { // It's a positional argument, so it could be a command
            if (potentialCommand == "list" || potentialCommand == "show" || potentialCommand == "pid" ||
                potentialCommand == "name" || potentialCommand == "user" || potentialCommand == "system" ||
                potentialCommand == "top" || potentialCommand == "signal" ||
                potentialCommand == "renice" || potentialCommand == "affinity" ||
                potentialCommand == "summary") {
                args.command = potentialCommand;
                cliArgs.erase(cliArgs.begin()); // Consume the command
                const bool hasTwoOperands = args.command == "signal" || args.command == "renice" ||
                                            args.command == "affinity";
                if ((!cliArgs.empty() && isHelpOption(cliArgs.front())) ||
                    (hasTwoOperands && cliArgs.size() > 1 && isHelpOption(cliArgs[1]))) {
                    args.showHelp = true;
                    return args;
                }
                if (args.command == "pid") {
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'pid' command requires a PID value.\n";
                        return std::nullopt;
                    }
                    if (auto pid = parseIntWithinRange(cliArgs.front()); pid && *pid > 0) {
                        args.pid = pid;
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid PID '" << cliArgs.front() << "'.\n";
                        return std::nullopt;
                    }
                } else if (args.command == "name" || args.command == "user") {
                    if (cliArgs.empty()) {
                        std::cerr << "Error: '" << args.command << "' command requires a "
                                  << (args.command == "name" ? "process name" : "username") << ".\n";
                        return std::nullopt;
                    }
                    if (isKnownOption(cliArgs.front())) {
                        std::cerr << "Error: Expected a value for '" << args.command << "', got '"
                                  << cliArgs.front() << "'. Use list --" << args.command << "=VALUE.\n";
                        return std::nullopt;
                    }
                    (args.command == "name" ? args.name : args.user) = cliArgs.front();
                    cliArgs.erase(cliArgs.begin());
                } else if (args.command == "signal") {
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'signal' command requires a PID value.\n";
                        return std::nullopt;
                    }
                    if (auto pid = parseIntWithinRange(cliArgs.front()); pid && *pid > 0) {
                        args.pid = pid;
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid PID '" << cliArgs.front() << "'.\n";
                        return std::nullopt;
                    }
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'signal' command requires a signal name or number.\n";
                        return std::nullopt;
                    }
                    if (auto resolved = resolveSignal(cliArgs.front())) {
                        args.signalNumber = resolved;
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid signal '" << cliArgs.front() << "'.\n";
                        return std::nullopt;
                    }
                } else if (args.command == "renice") {
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'renice' command requires a PID value.\n";
                        return std::nullopt;
                    }
                    if (auto pid = parseIntWithinRange(cliArgs.front()); pid && *pid > 0) {
                        args.pid = pid;
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid PID '" << cliArgs.front() << "'.\n";
                        return std::nullopt;
                    }
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'renice' command requires a nice value (-20..19).\n";
                        return std::nullopt;
                    }
                    constexpr int kMinNice = -20;
                    constexpr int kMaxNice = 19;
                    auto nice = parseIntWithinRange(cliArgs.front());
                    if (!nice || *nice < kMinNice || *nice > kMaxNice) {
                        std::cerr << "Error: Invalid nice value '" << cliArgs.front()
                                  << "' (expected -20..19).\n";
                        return std::nullopt;
                    }
                    args.niceValue = nice;
                    cliArgs.erase(cliArgs.begin());
                } else if (args.command == "affinity") {
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'affinity' command requires a PID value.\n";
                        return std::nullopt;
                    }
                    if (auto pid = parseIntWithinRange(cliArgs.front()); pid && *pid > 0) {
                        args.pid = pid;
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid PID '" << cliArgs.front() << "'.\n";
                        return std::nullopt;
                    }
                    if (cliArgs.empty()) {
                        std::cerr << "Error: 'affinity' command requires a CPU list (e.g. 0,2-3).\n";
                        return std::nullopt;
                    }
                    if (auto cpus = parseCpuList(cliArgs.front())) {
                        args.affinityCpus = std::move(cpus);
                        cliArgs.erase(cliArgs.begin());
                    } else {
                        std::cerr << "Error: Invalid CPU list '" << cliArgs.front()
                                  << "' (expected indices/ranges like 0,2-3, at most " << CPU_SETSIZE - 1 << ").\n";
                        return std::nullopt;
                    }
                }
            } else if (potentialCommand == "help") {
                args.showHelp = true;
                return args;
            } else {
                // If it's not a recognized command, it's an error.
                std::cerr << "Error: Unknown command '" << potentialCommand << "'.\n";
                return std::nullopt;
            }
        }
    }

    // If no explicit command like "list" or "show" was given, default to "list".
    if (args.command.empty()) {
        args.command = "list";
    }

    // Match a whole command name in the space-delimited scope lists.
    const std::string command = " " + args.command + " ";
    std::vector<std::string_view> options;
    for (size_t i = 0; i < cliArgs.size(); ++i) {
        const std::string_view word = cliArgs[i];
        const auto equals = optionEquals(word);
        const auto arg = word.substr(0, equals);
        const bool needsPort = arg == "--network" && listingCommands.contains(command);
        std::optional<std::string_view> attachedValue;
        if (equals != std::string_view::npos) {
            attachedValue = word.substr(equals + 1);
        }
        std::string_view option = arg;

        const auto readValue = [&](std::string_view valueOption, std::string_view requirement = "an argument",
                                   bool text = false) -> std::optional<std::string_view> {
            if (attachedValue) {
                return std::exchange(attachedValue, std::nullopt);
            }
            if (i + 1 >= cliArgs.size() || (needsPort && isKnownOption(cliArgs[i + 1]))) {
                if (!requirement.empty()) {
                    std::cerr << "Error: " << valueOption << " requires " << requirement << ".\n";
                }
                return std::nullopt;
            }
            const std::string_view next = cliArgs[i + 1];
            if (text && isKnownOption(next)) {
                std::cerr << "Error: Expected a value for " << valueOption << ", got '" << next
                          << "'. Use " << valueOption << "=VALUE.\n";
                return std::nullopt;
            }
            if (requirement.empty() && !isIntegerArgument(next)) return std::nullopt;
            ++i;
            return next;
        };

        if (isHelpOption(arg)) {
            args.showHelp = true;
        } else if (arg == "--pid" || arg == "-p") {
            const auto value = readValue("--pid");
            if (!value) {
                return std::nullopt;
            }
            if (auto pid = parseIntWithinRange(*value); pid && *pid > 0) {
                args.pid = pid;
            } else {
                std::cerr << "Error: Invalid PID '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--name") {
            const auto value = readValue("--name", "an argument", true);
            if (!value) {
                return std::nullopt;
            }
            args.name = *value;
        } else if (arg == "--user" || arg == "-u") {
            const auto value = readValue("--user", "an argument", true);
            if (!value) {
                return std::nullopt;
            }
            args.user = *value;
        } else if (arg == "--state" || arg == "-s") {
            const auto value = readValue("--state");
            if (!value) {
                return std::nullopt;
            }
            const std::string state = *value == "t" ? "t" : utils::toUpper(*value);
            constexpr std::string_view validStates = "RSDTtZXxKWPI";
            if (state.size() != 1 || !validStates.contains(state)) {
                std::cerr << "Error: Invalid state '" << *value
                          << "'. Use R, S, D, T, t, Z, X, x, K, W, P, or I.\n";
                return std::nullopt;
            }
            args.stateFilter = state.front();
        } else if (arg == "--sort-by") {
            const auto value = readValue("--sort-by");
            if (!value) {
                return std::nullopt;
            }
            auto field = stringToProcessSortField(*value);
            if (!field) {
                std::cerr << "Error: Invalid sort field '" << *value << "'.\n";
                return std::nullopt;
            }
            args.sortBy = field;
        } else if (arg == "--sort-order") {
            const auto value = readValue("--sort-order", "an argument (asc or desc)");
            if (!value) {
                return std::nullopt;
            }
            std::string orderStr = utils::toLower(*value);
            if (orderStr == "asc") {
                args.sortOrder = SortOrder::asc;
            } else if (orderStr == "desc") {
                args.sortOrder = SortOrder::desc;
            } else {
                std::cerr << "Error: Invalid sort order '" << *value << "'. Use 'asc' or 'desc'.\n";
                return std::nullopt;
            }
        } else if (arg == "--brief" || arg == "-b") {
            args.briefMode = true;
        } else if (arg == "--columns") {
            const auto value = readValue("--columns");
            if (!value) {
                return std::nullopt;
            }
            args.selectedColumns = utils::split(*value, ',');
            for (auto column = args.selectedColumns.begin(); column != args.selectedColumns.end(); ++column) {
                *column = utils::toLower(utils::trim(*column));
                if (!isValidColumn(*column)) {
                    std::cerr << "Error: Invalid column '" << *column << "'.\n";
                    return std::nullopt;
                }
                if (std::ranges::find(args.selectedColumns.begin(), column, *column) != column) {
                    std::cerr << "Error: Duplicate column '" << *column << "' in --columns for the '"
                              << args.command << "' command.\n";
                    return std::nullopt;
                }
            }
        } else if (arg == "--field") {
            const auto value = readValue("--field", "a field name");
            if (!value) {
                return std::nullopt;
            }
            std::string field = utils::toLower(utils::trim(*value));
            if (!isValidColumn(field)) {
                std::cerr << "Error: Invalid field '" << field << "'.\n";
                return std::nullopt;
            }
            args.singleField = field;
        } else if (arg == "--no-truncate-cmdline") {
            args.noTruncateCmdline = true;
        } else if (arg == "--output" || arg == "-o") { // Renamed from --format to --output
            const auto value = readValue("--output");
            if (!value) {
                return std::nullopt;
            }
            std::string format = utils::toLower(*value);
            if (format == "csv" || format == "json" || format == "table" ||
                format == "vertical" || format == "tree" || format == "ndjson") {
                args.outputFormat = format;
            } else {
                std::cerr << "Error: Invalid output format '" << *value << "'. Use 'csv', 'json', 'ndjson', 'table', 'vertical', or 'tree'.\n";
                return std::nullopt;
            }
        } else if (arg == "--children") {
            args.showChildren = true;
        } else if (arg == "--descendants") {
            args.showDescendants = true;
        } else if (arg == "--threads") {
            args.showThreads = true;
        } else if (arg == "--open-files") {
            args.showOpenFiles = true;
        } else if (arg == "--ppid") {
            const auto value = readValue("--ppid");
            if (!value) {
                return std::nullopt;
            }
            if (auto ppid = parseIntWithinRange(*value)) {
                args.ppidFilter = ppid;
            } else {
                std::cerr << "Error: Invalid PPID '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--network") {
            const auto value = readValue(arg, needsPort ? "a port in 1-65535" : "");
            if (!value) {
                if (needsPort) return std::nullopt;
                args.showNetworkConnections = true;
            } else if (const auto port = parsePort(*value)) {
                option = "--network <port>";
                args.networkPortFilter = port;
            } else {
                std::cerr << "Error: Invalid port '" << *value << "' for --network. Use 1-65535.\n";
                return std::nullopt;
            }
        } else if (arg == "--env" || arg == "--environment") {
            args.showEnv = true;
        } else if (arg == "--maps") {
            args.showMemoryMaps = true;
        } else if (arg == "--limits") {
            args.showLimits = true;
        } else if (arg == "--cgroup") {
            args.showCgroupInfo = true;
        } else if (arg == "--affinity") {
            args.showAffinity = true;
        } else if (arg == "--perf" || arg == "--watch") {
            const auto value = readValue(arg, {});
            const auto interval = value ? parseIntWithinRange(*value) : std::nullopt;
            if (value && (!interval || *interval <= 0)) {
                std::cerr << "Error: Invalid value for " << arg << " '" << *value
                          << "'. Use a positive integer.\n";
                return std::nullopt;
            }
            if (arg == "--perf") {
                args.showPerf = true;
                args.perfDurationMs = interval.value_or(args.perfDurationMs);
            } else {
                args.watchIntervalSeconds = interval.value_or(ParsedArguments::kDefaultWatchIntervalSeconds);
            }
        } else if (arg == "--count") {
            const auto value = readValue("--count", "a positive integer argument");
            if (!value) {
                return std::nullopt;
            }
            if (auto count = parseIntWithinRange(*value); count && *count > 0) {
                args.topCount = static_cast<int>(*count);
            } else {
                std::cerr << "Error: Invalid value for --count '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--io") {
            args.topByIo = true;
        } else if (arg == "--mem") {
            args.topByMem = true;
        } else if (arg == "--uid") {
            const auto value = readValue("--uid");
            if (!value) {
                return std::nullopt;
            }
            const std::string trimmed = utils::trim(*value);
            std::string_view digits = trimmed;
            // Keep the numeric spellings previously accepted for non-negative UIDs.
            if (digits.starts_with('+') ||
                (digits.starts_with('-') && digits.find_first_not_of('0', 1) == std::string_view::npos)) {
                digits.remove_prefix(1);
            }
            if (auto uid = utils::parseInteger<uint32_t>(digits); uid && *uid != std::numeric_limits<uint32_t>::max()) {
                args.uidFilter = uid;
            } else {
                std::cerr << "Error: Invalid UID '" << *value << "'. Use 0-4294967294.\n";
                return std::nullopt;
            }
        } else if (arg == "--min-rss") {
            const auto value = readValue("--min-rss", "an argument (KB)");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.minRssKb = static_cast<long long>(*val);
            } else {
                std::cerr << "Error: Invalid value for --min-rss '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--max-rss") {
            const auto value = readValue("--max-rss", "an argument (KB)");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.maxRssKb = static_cast<long long>(*val);
            } else {
                std::cerr << "Error: Invalid value for --max-rss '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--min-threads") {
            const auto value = readValue("--min-threads");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.minThreads = *val;
            } else {
                std::cerr << "Error: Invalid value for --min-threads '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--max-threads") {
            const auto value = readValue("--max-threads");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.maxThreads = *val;
            } else {
                std::cerr << "Error: Invalid value for --max-threads '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--cmdline") {
            const auto value = readValue("--cmdline", "an argument", true);
            if (!value) {
                return std::nullopt;
            }
            args.cmdlineFilter = *value;
        } else if (arg == "--exec-path") {
            const auto value = readValue("--exec-path", "an argument", true);
            if (!value) {
                return std::nullopt;
            }
            args.executablePathFilter = *value;
        } else if (arg == "--remote-port") {
            const auto value = readValue("--remote-port", "a port argument");
            if (!value) {
                return std::nullopt;
            }
            if (auto port = parsePort(*value)) {
                args.networkRemotePort = port;
            } else {
                std::cerr << "Error: --remote-port requires a port in 1-65535.\n";
                return std::nullopt;
            }
        } else if (arg == "--remote-addr") {
            const auto value = readValue("--remote-addr", "an argument", true);
            if (!value) {
                return std::nullopt;
            }
            args.networkRemoteAddrFilter = *value;
        } else if (arg == "--net-protocol" || arg == "--net-state") {
            const auto value = readValue(arg);
            if (!value) {
                return std::nullopt;
            }
            const bool isProtocol = arg == "--net-protocol";
            const auto validValues = isProtocol ? std::span<const std::string_view>{networkProtocols}
                                                : std::span<const std::string_view>{networkStates};
            auto normalized = utils::toUpper(*value);
            if (std::ranges::find(validValues, normalized) == validValues.end()) {
                std::cerr << "Error: Invalid value for " << arg << " '" << *value << "'. Valid values:";
                for (const auto valid : validValues) {
                    std::cerr << ' ' << valid;
                }
                std::cerr << '\n';
                return std::nullopt;
            }
            (isProtocol ? args.networkProtocol : args.networkState) = std::move(normalized);
        } else if (arg == "--name-regex" || arg == "--cmdline-regex" ||
                   arg == "--exec-path-regex" || arg == "--remote-addr-regex") {
            const auto value = readValue(arg, "a pattern argument", true);
            if (!value) {
                return std::nullopt;
            }
            std::string pattern(*value);
            if (!compileFilterRegex(pattern)) {
                std::cerr << "Error: invalid regex for " << arg << " '" << pattern << "'.\n";
                return std::nullopt;
            }
            if (arg == "--name-regex") {
                args.nameRegexPattern = std::move(pattern);
            } else if (arg == "--cmdline-regex") {
                args.cmdlineRegexPattern = std::move(pattern);
            } else if (arg == "--exec-path-regex") {
                args.executablePathRegexPattern = std::move(pattern);
            } else {
                args.networkRemoteAddrRegexPattern = std::move(pattern);
            }
        } else if (arg == "--min-vm") {
            const auto value = readValue("--min-vm", "an argument (KB)");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.minVmKb = static_cast<long long>(*val);
            } else {
                std::cerr << "Error: Invalid value for --min-vm '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--max-vm") {
            const auto value = readValue("--max-vm", "an argument (KB)");
            if (!value) {
                return std::nullopt;
            }
            if (auto val = utils::toLong(*value)) {
                args.maxVmKb = static_cast<long long>(*val);
            } else {
                std::cerr << "Error: Invalid value for --max-vm '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--min-priority") {
            const auto value = readValue("--min-priority");
            if (!value) {
                return std::nullopt;
            }
            args.minPriority = parseIntWithinRange(*value);
            if (!args.minPriority) {
                std::cerr << "Error: Invalid value for --min-priority '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (arg == "--max-priority") {
            const auto value = readValue("--max-priority");
            if (!value) {
                return std::nullopt;
            }
            args.maxPriority = parseIntWithinRange(*value);
            if (!args.maxPriority) {
                std::cerr << "Error: Invalid value for --max-priority '" << *value << "'.\n";
                return std::nullopt;
            }
        } else if (word.starts_with('-')) {
            // This catches any unknown options that start with '-'
            std::cerr << "Error: Unknown option '" << word << "'.\n";
            return std::nullopt;
        } else {
            std::cerr << "Error: Unexpected argument '" << word << "'.\n";
            return std::nullopt;
        }
        if (attachedValue) {
            std::cerr << "Error: " << arg << " does not take a value.\n";
            return std::nullopt;
        }
        if (args.showHelp) {
            return args;
        }
        options.push_back(option);
    }

    std::string_view inspectionOption;
    for (const auto option : options) {
        const bool isOutput = option == "--output" || option == "-o";
        std::string_view scopeOption = option;
        if (isOutput && args.outputFormat == "json") {
            scopeOption = "--output json";
        }
        const auto scope = findOptionScope(scopeOption);
        if (scope == optionScopes.end() || !scope->second.contains(command)) {
            std::cerr << "Error: " << option;
            if (isOutput) {
                std::cerr << ' ' << *args.outputFormat;
            }
            std::cerr << " cannot be used with the '" << args.command << "' command.\n";
            return std::nullopt;
        }
        if (scope->second == inspectionCommands) {
            inspectionOption = option;
        }
    }

    if (args.command == "show" && !args.pid.has_value()) {
        std::cerr << "Error: 'show' command requires a PID using --pid or -p.\n";
        return std::nullopt;
    }
    if (args.topByIo && args.topByMem) {
        std::cerr << "Error: --io and --mem cannot be combined for the 'top' command.\n";
        return std::nullopt;
    }
    if (args.watchIntervalSeconds && args.outputFormat == "json") {
        std::cerr << "Error: --watch cannot be combined with --output json for the '"
                  << args.command << "' command.\n";
        return std::nullopt;
    }
    if (args.singleField && (args.outputFormat || !args.selectedColumns.empty())) {
        std::cerr << "Error: --field cannot be combined with " << (args.outputFormat ? "--output" : "--columns")
                  << " for the '" << args.command << "' command.\n";
        return std::nullopt;
    }
    if (!args.selectedColumns.empty() && (args.outputFormat == "vertical" || args.outputFormat == "tree")) {
        std::cerr << "Error: --columns cannot be combined with --output " << *args.outputFormat
                  << " for the '" << args.command << "' command.\n";
        return std::nullopt;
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
            return std::nullopt;
        }
    }

    return args;
}

bool hasStaticProcessFilter(const ParsedArguments& args) {
    // Keep in sync with makeProcessFilter so top applies every static criterion.
    return args.pid || args.name || args.nameRegexPattern || args.cmdlineFilter ||
           args.cmdlineRegexPattern || args.executablePathFilter ||
           args.executablePathRegexPattern || args.user || args.stateFilter ||
           args.uidFilter || args.ppidFilter || args.minRssKb || args.maxRssKb ||
           args.minVmKb || args.maxVmKb || args.minThreads || args.maxThreads ||
           args.minPriority || args.maxPriority;
}
