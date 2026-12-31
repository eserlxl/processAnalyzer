// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CLI_ARGS_H
#define CLI_ARGS_H

#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <regex>
#include <set>
#include <span>
#include "analyzer/process_model.h" // For ProcessSortField, SortOrder

namespace process_analyzer {

struct ParsedArguments {
    std::string command;
    std::optional<int> pid;
    std::set<int> pids; // Only for several distinct PIDs. One PID uses a direct lookup.
    std::optional<std::string> name;
    std::optional<std::string> user;
    std::optional<char> stateFilter;
    std::set<char> states; // Several distinct states. The parser puts a single one into stateFilter.
    std::optional<ProcessSortField> sortBy;
    SortOrder sortOrder = SortOrder::asc; // Default to ascending
    bool briefMode = false;
    std::vector<std::string> selectedColumns;
    bool noTruncateCmdline = false;
    std::optional<std::string> outputFormat;
    std::optional<std::string> singleField;   // --field <NAME>: emit one raw value per process per line (no header/quotes).
    bool showAncestors = false;
    bool showChildren = false;
    bool showDescendants = false;             // Show the full descendant subtree (--descendants).
    bool showOpenFiles = false;
    bool showThreads = false;
    bool showHelp = false;
    bool showVersion = false;
    bool filtered = false;                    // Any filter is set. Without this, `top` by CPU or I/O ignores them.
    std::optional<int> subtreePid;
    std::optional<int> ppidFilter;            // Stores the PPID value for the --ppid filter.
    bool showNetworkConnections = false;      // Flag to indicate if --network option was used.
    std::optional<uint16_t> networkLocalPort; // Local port (--local-port).
    std::optional<uint16_t> networkRemotePort;             // Remote port (--remote-port).
    std::optional<std::string> networkLocalAddrFilter;        // Local address substring (--local-addr).
    std::optional<std::string> networkLocalAddrRegexPattern;  // Local address regex (--local-addr-regex).
    std::optional<std::string> networkRemoteAddrFilter;       // Remote address substring (--remote-addr).
    std::optional<std::string> networkRemoteAddrRegexPattern; // Remote address regex (--remote-addr-regex).
    std::optional<std::string> networkProtocol;            // Upper case, sorted, e.g. TCP or TCP,TCP6 (--net-protocol).
    std::optional<std::string> networkState;               // Connection state, e.g. LISTEN (--net-state).
    std::optional<long long> minRssKb;        // Minimum resident memory in KB (--min-rss).
    std::optional<long long> maxRssKb;        // Maximum resident memory in KB (--max-rss).
    std::optional<long> minThreads;           // Minimum thread count (--min-threads).
    std::optional<long> maxThreads;           // Maximum thread count (--max-threads).
    std::optional<uint32_t> uidFilter;        // Filter by numeric UID (--uid).
    std::optional<std::string> cmdlineFilter; // Filter by cmdline substring (--cmdline).
    std::optional<std::string> nameRegexPattern;    // Filter by name regex (--name-regex).
    std::optional<std::string> cmdlineRegexPattern; // Filter by cmdline regex (--cmdline-regex).
    std::optional<std::string> executablePathFilter;       // Filter by executable path substring (--exec-path).
    std::optional<std::string> executablePathRegexPattern; // Filter by executable path regex (--exec-path-regex).
    std::optional<std::string> cwdFilter;
    std::optional<std::string> cwdRegexPattern;
    std::optional<std::string> openFileFilter;
    std::optional<std::string> openFileRegexPattern;
    std::optional<long long> minVmKb;         // Minimum virtual memory in KB (--min-vm).
    std::optional<long long> maxVmKb;         // Maximum virtual memory in KB (--max-vm).
    std::optional<int> minPriority;           // Minimum process priority (--min-priority).
    std::optional<int> maxPriority;           // Maximum process priority (--max-priority).
    bool showEnv = false;                     // Show environment variables (--env).
    bool showMemoryMaps = false;              // Show memory maps (--maps).
    bool showLimits = false;                  // Show resource limits (--limits).
    bool showCgroupInfo = false;              // Show cgroup membership (--cgroup).
    bool showAffinity = false;                // Show CPU affinity mask (--affinity).
    bool showPerf = false;                    // Show performance metrics (--perf).
    static constexpr int kDefaultPerfDurationMs = 200;
    int perfDurationMs = kDefaultPerfDurationMs; // Sample duration in ms for --perf.
    std::optional<int> sampleDurationMs;      // --sample MS: top and system have different defaults.
    static constexpr int kDefaultWatchIntervalSeconds = 2;
    std::optional<int> watchIntervalSeconds;  // --watch [SECONDS]: refresh system, top or summary.
    std::optional<int> iterations;            // --iterations N: report limit for --watch.
    std::optional<int> topCount;              // --count N: row limit for top, list, name and user.
    bool topByIo = false;                     // --io: rank the top command by disk I/O instead of CPU.
    bool topByMem = false;                    // --mem: rank the top command by resident memory.
    std::optional<int> signalNumber;          // Resolved signal number for the `signal` command.
    std::optional<int> niceValue;             // Nice value (-20..19) for the `renice` command.
    std::optional<std::vector<int>> affinityCpus; // Sorted, unique CPU set for the `affinity` command.
};

std::optional<ParsedArguments> parseCommandLine(std::span<char* const> argv);

// For std::regex_search() without flags, and only to ask whether there is a match.
// Empty when the pattern is no valid regular expression.
[[nodiscard]] std::optional<std::regex> compileFilterRegex(const std::string& pattern);

// Names each text filter whose text looks like something else: an option of this program, as in `--name --user`,
// a regular expression, or, for an address, a text that no address holds.
void noteMisplacedTexts(const ParsedArguments& args, std::ostream& notes);

struct SortFieldSpec {
    std::string_view name;
    ProcessSortField field;
};

// All recognized --sort-by names and their sort fields, in help-text order.
[[nodiscard]] std::span<const SortFieldSpec> sortFieldSpecs();

void printUsage();

} // namespace process_analyzer

#endif // CLI_ARGS_H
