// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/commands.h"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <future>
#include <iomanip>
#include <iostream>
#include <optional>
#include <poll.h>
#include <pwd.h>
#include <ranges>
#include <sched.h>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "analyzer/core.h"
#include "analyzer/internal/filter_helpers.h"
#include "analyzer/internal/helpers.h"
#include "cli/args.h"
#include "cli/output.h"
#include "cli/summary.h"
#include "utils/string.h"
#include "utils/time.h"

namespace process_analyzer {

namespace {

int processErrorStatus(const std::error_code& error) {
    return error == std::errc::no_such_process ? ExitStatus::noMatch : ExitStatus::error;
}

std::string errorMessage(const std::error_code& error) {
    std::string text = error.message();
    constexpr std::string_view prefix = "Analyzer: ";
    if (text.starts_with(prefix)) text.erase(0, prefix.size());
    return text;
}

void printEmptyProcError(const ProcessAnalyzer& analyzer) {
    std::cerr << "Error: no process can be read in " << analyzer.getProcPath().string()
              << ". Is it mounted?\n";
}

bool reportEmptyProc(const ProcessAnalyzer& analyzer, std::string_view action) {
    const auto pids = analyzer.getPids();
    if (!pids) {
        std::cerr << "Error " << action << ": " << errorMessage(pids.error()) << "\n";
        return true;
    }
    if (pids->empty()) {
        printEmptyProcError(analyzer);
        return true;
    }
    return false;
}

int runSignal(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.signalNumber.has_value()) {
        std::cerr << "Internal error: signal command requires a PID and a signal.\n";
        return ExitStatus::error;
    }
    auto result = analyzer.sendSignal(*args.pid, *args.signalNumber);
    if (!result) {
        std::cerr << "Error sending signal " << *args.signalNumber
                  << " to process " << *args.pid << ": "
                  << errorMessage(result.error()) << "\n";
        return processErrorStatus(result.error());
    }
    if (*args.signalNumber == 0) {
        std::cout << "Process " << *args.pid << " exists and can be signaled.\n";
    } else {
        std::cout << "Sent signal " << *args.signalNumber
                  << " to process " << *args.pid << ".\n";
    }
    return ExitStatus::ok;
}

int runRenice(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.niceValue.has_value()) {
        std::cerr << "Internal error: renice command requires a PID and a nice value.\n";
        return ExitStatus::error;
    }
    auto result = analyzer.setProcessNiceValue(*args.pid, *args.niceValue);
    if (!result) {
        std::cerr << "Error setting nice value " << *args.niceValue
                  << " on process " << *args.pid << ": "
                  << errorMessage(result.error()) << "\n";
        return processErrorStatus(result.error());
    }
    std::cout << "Set nice value of the main thread of process " << *args.pid
              << " to " << *args.niceValue << ".\n";
    return ExitStatus::ok;
}

// The list in /proc can also name CPUs that are switched off or missing, because a virtual machine often has room for
// more than it has. sched_getaffinity() leaves them out, as taskset does. It knows only the processes of this system
// and, with a mask of this size, machines with room for at most 1024 CPUs.
utils::Result<CpuSet> readUsableCpus(const ProcessAnalyzer& analyzer, int pid) {
    cpu_set_t mask;
    if (!Internal::checkControlTarget(analyzer.getProcPath(), pid) ||
        ::sched_getaffinity(pid, sizeof(mask), &mask) != 0) {
        return analyzer.getProcessCpuAffinity(pid);
    }
    CpuSet usable;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
        if (CPU_ISSET(static_cast<std::size_t>(cpu), &mask)) usable.cpus.push_back(cpu);
    }
    return usable;
}

int runAffinity(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.affinityCpus.has_value()) {
        std::cerr << "Internal error: affinity command requires a PID and a CPU list.\n";
        return ExitStatus::error;
    }
    CpuSet desired{*args.affinityCpus};
    auto result = analyzer.setProcessCpuAffinity(*args.pid, desired);
    if (!result) {
        std::cerr << "Error setting CPU affinity on process " << *args.pid
                  << ": " << errorMessage(result.error()) << "\n";
        return processErrorStatus(result.error());
    }
    // The kernel leaves out CPUs that do not exist or that the process may not use.
    const auto effective = readUsableCpus(analyzer, *args.pid);
    if (!effective) {
        std::cerr << "Error reading back the new CPU affinity of process " << *args.pid
                  << ": " << errorMessage(effective.error()) << "\n";
        return ExitStatus::error;
    }
    std::cout << "Set CPU affinity of the main thread of process " << *args.pid << " to";
    for (int cpu : effective->cpus) {
        std::cout << " " << cpu;
    }
    std::cout << ".\n";
    return ExitStatus::ok;
}

// An address as the socket tables spell it. Some routers print 2001:DB8::1, and Java prints 2001:db8:0:0:0:0:0:1.
std::string usualAddress(const std::string& text) {
    in6_addr address{};
    std::array<char, INET6_ADDRSTRLEN> usual{};
    // A short form such as ::ffff:10 can be the beginning of another address.
    const bool longForm = !text.contains("::") && ::inet_pton(AF_INET6, text.c_str(), &address) == 1 &&
        ::inet_ntop(AF_INET6, &address, usual.data(), usual.size()) != nullptr;
    return longForm ? std::string(usual.data()) : utils::toLower(text);
}

utils::Result<ProcessFilter> makeProcessFilter(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    ProcessFilter filter;
    filter.pidFilter = args.pid;
    std::optional<std::set<std::pair<pid_t, long long>>> subtree;
    if (args.subtreePid) {
        const auto tree = Internal::listProcessTree(analyzer, *args.subtreePid);
        if (!tree) return std::unexpected(tree.error());
        if (tree->empty()) filter.pidFilter = 0; // No process has this PID, so the search reads none.
        subtree.emplace(tree->begin(), tree->end());
    }
    std::string self;
    if (args.name || args.nameRegexPattern || args.cmdlineFilter || args.cmdlineRegexPattern ||
        args.executablePathFilter || args.executablePathRegexPattern || args.cwdFilter || args.cwdRegexPattern ||
        args.openFileFilter || args.openFileRegexPattern) {
        // Like pgrep, text searches leave this program itself out.
        std::error_code noLink;
        self = std::filesystem::read_symlink(analyzer.getProcPath() / "self", noLink);
    }
    std::optional<std::regex> cmdline;
    if (args.cmdlineRegexPattern) cmdline = compileFilterRegex(*args.cmdlineRegexPattern);
    if (!args.pids.empty() || subtree || !args.states.empty() || args.name || !self.empty() || cmdline) {
        filter.customPredicate = [pids = args.pids, subtree = std::move(subtree), states = args.states,
                                  name = args.name.value_or(""), self, cmdline](const ProcessInfo& process) {
            if (!pids.empty() && !pids.contains(process.pid)) return false;
            if (subtree && !subtree->contains({process.pid, process.startTimeTicks})) return false;
            if (!states.empty() && (process.state.empty() || !states.contains(process.state.front()))) return false;
            // Search long command lines last, before reading descriptors.
            return utils::containsIgnoreCase(process.name, name) && std::to_string(process.pid) != self &&
                (!cmdline || std::regex_search(process.cmdline, *cmdline));
        };
    }
    if (args.nameRegexPattern) filter.nameRegex = compileFilterRegex(*args.nameRegexPattern);
    if (args.executablePathFilter) filter.executablePathContains = *args.executablePathFilter;
    if (args.executablePathRegexPattern) filter.executablePathRegex = compileFilterRegex(*args.executablePathRegexPattern);
    filter.currentWorkingDirectoryContains = args.cwdFilter;
    if (args.cwdRegexPattern) filter.currentWorkingDirectoryRegex = compileFilterRegex(*args.cwdRegexPattern);
    filter.openFileContains = args.openFileFilter;
    if (args.openFileRegexPattern) filter.openFileRegex = compileFilterRegex(*args.openFileRegexPattern);
    if (args.ppidFilter) filter.ppidFilter = args.ppidFilter;
    filter.stateFilter = args.stateFilter;
    filter.minResidentMemoryKB = args.minRssKb;
    filter.maxResidentMemoryKB = args.maxRssKb;
    filter.minThreads = args.minThreads;
    filter.maxThreads = args.maxThreads;
    filter.uidFilter = args.uidFilter;
    if (args.user) {
        // An account can have a number as its name, so a number is a user ID only without such an account.
        const passwd* account = ::getpwnam(args.user->c_str());
        const auto uid = account != nullptr ? account->pw_uid : utils::parseInteger<uint32_t>(*args.user);
        if (uid && filter.uidFilter.value_or(*uid) == *uid) {
            filter.uidFilter = uid;
        } else {
            filter.userFilter = *args.user; // finds nothing: the account is unknown, or --uid names another one
        }
    }
    if (args.cmdlineFilter) filter.cmdlineContains = *args.cmdlineFilter;
    filter.minVirtualMemoryKB = args.minVmKb;
    filter.maxVirtualMemoryKB = args.maxVmKb;
    filter.minPriority = args.minPriority;
    filter.maxPriority = args.maxPriority;
    if (args.networkLocalPort || args.networkRemotePort || args.networkLocalAddrFilter ||
        args.networkLocalAddrRegexPattern || args.networkRemoteAddrFilter || args.networkRemoteAddrRegexPattern ||
        args.networkProtocol || args.networkState) {
        ProcessFilter::NetworkFilterCriteria netCrit;
        netCrit.localPort = args.networkLocalPort;
        netCrit.remotePort = args.networkRemotePort;
        if (args.networkLocalAddrFilter) netCrit.localAddressContains = usualAddress(*args.networkLocalAddrFilter);
        if (args.networkLocalAddrRegexPattern) netCrit.localAddressRegex = compileFilterRegex(*args.networkLocalAddrRegexPattern);
        if (args.networkRemoteAddrFilter) netCrit.remoteAddressContains = usualAddress(*args.networkRemoteAddrFilter);
        if (args.networkRemoteAddrRegexPattern) netCrit.remoteAddressRegex = compileFilterRegex(*args.networkRemoteAddrRegexPattern);
        if (args.networkProtocol) {
            const auto& protocol = *args.networkProtocol;
            if (protocol == "TCP,TCP6") {
                netCrit.socketType = SocketType::tcp;
            } else if (protocol == "UDP,UDP6") {
                netCrit.socketType = SocketType::udp;
            } else if (protocol == "TCP,UDP") {
                netCrit.addressFamily = AddressFamily::iPv4;
            } else if (protocol == "TCP6,UDP6") {
                netCrit.addressFamily = AddressFamily::iPv6;
            } else if (!protocol.contains(',')) {
                netCrit.socketType = protocol.starts_with("UDP") ? SocketType::udp : SocketType::tcp;
                netCrit.addressFamily = protocol.ends_with('6') ? AddressFamily::iPv6 : AddressFamily::iPv4;
            }
            // With all four, an empty criterion still requires a socket.
        }
        netCrit.state = args.networkState;
        filter.networkConnectionFilter = netCrit;
    }
    return filter;
}

// Whether a socket of our own network namespace passes the connection filter, if there is one and the tables are readable.
std::optional<bool> findSocket(const ProcessFilter& filter, const ProcessAnalyzer& analyzer) {
    if (!filter.networkConnectionFilter) return std::nullopt;
    const auto found = Internal::hasOpenSocket(analyzer.getProcPath(), *filter.networkConnectionFilter);
    return found ? std::optional(*found) : std::nullopt;
}

// Why nobody, not even root, can find a process by the wanted state of its connection. Empty if somebody can.
std::string reasonAgainstState(const ProcessFilter& filter) {
    if (!filter.networkConnectionFilter || !filter.networkConnectionFilter->state) return "";
    const auto& state = *filter.networkConnectionFilter->state;
    const auto type = filter.networkConnectionFilter->socketType;
    if (type == SocketType::udp && state != "UNCONN" && state != "ESTABLISHED" && state != "UNKNOWN") {
        return "a UDP socket is never " + state + ". Look for one that waits for data with --net-state UNCONN.";
    }
    if (type == SocketType::tcp && state == "UNCONN") {
        return "a TCP socket is never UNCONN. Look for one that waits for connections with --net-state LISTEN.";
    }
    if (state == "CLOSE") return "the kernel does not list closed TCP sockets.";
    return state == "TIME_WAIT" ? "a connection in TIME_WAIT no longer belongs to a process." : "";
}

// An empty search does not prove that there is no such process. Returns the result of findSocket().
std::optional<bool> explainNoMatch(const ParsedArguments& args, const ProcessFilter& filter,
                                   const ProcessAnalyzer& analyzer, std::ostream& notes = std::cerr) {
    noteMisplacedTexts(args, notes);
    if (filter.userFilter && !filter.uidFilter) {
        notes << "Note: no account named '" << *filter.userFilter << "' was found.\n";
    }
    constexpr std::size_t kernelNameBytes = 15;
    if (args.name && args.name->size() > kernelNameBytes) {
        notes << "Note: Linux cuts the names of user processes to 15 bytes. Look for a longer name with --cmdline.\n";
    }
    const auto socketFound = findSocket(filter, analyzer);
    if (const auto reason = reasonAgainstState(filter); !reason.empty() && socketFound != true) {
        notes << "Note: " << reason << '\n';
        return socketFound;
    }
    if (args.networkProtocol == "TCP" || args.networkProtocol == "UDP") {
        const auto& protocol = *args.networkProtocol;
        ProcessFilter ipv6 = filter;
        ipv6.networkConnectionFilter->addressFamily = AddressFamily::iPv6;
        const auto matches = analyzer.queryProcesses(ipv6);
        if (matches && !matches->empty()) {
            notes << "Note: " << protocol << " stands for IPv4 sockets, but an IPv6 socket matches. "
                         "Look for both with --net-protocol " << protocol << ',' << protocol << "6.\n";
        }
    }
    if (socketFound == true) notes << "Note: a socket matches, but this search found no process that holds it.\n";
    const bool executable = filter.executablePathContains || filter.executablePathRegex;
    const bool cwd = filter.currentWorkingDirectoryContains || filter.currentWorkingDirectoryRegex;
    const bool descriptors = filter.networkConnectionFilter || filter.openFileContains || filter.openFileRegex;
    if (!descriptors && !executable && !cwd) return socketFound;
    ProcessFilter remaining = filter;
    remaining.networkConnectionFilter.reset();
    remaining.openFileContains.reset();
    remaining.openFileRegex.reset();
    // The paths can be unreadable, so the search takes a process without one and the loop looks for the reason. A pattern
    // needs long to search a long command line, so a path that is known and does not match comes first.
    ProcessFilter paths;
    paths.executablePathContains = std::exchange(remaining.executablePathContains, {});
    paths.executablePathRegex = std::exchange(remaining.executablePathRegex, {});
    paths.currentWorkingDirectoryContains = std::exchange(remaining.currentWorkingDirectoryContains, {});
    paths.currentWorkingDirectoryRegex = std::exchange(remaining.currentWorkingDirectoryRegex, {});
    const auto hasUnknownPath = [&](const ProcessInfo& process) {
        return (executable && process.executablePath.empty()) || (cwd && process.currentWorkingDirectory.empty());
    };
    remaining.customPredicate = [&, search = std::move(remaining.customPredicate)](const ProcessInfo& process) {
        return (hasUnknownPath(process) || (descriptors && Internal::passesStaticFilters(paths, process))) &&
            (!search || (*search)(process));
    };
    for (const auto& process : analyzer.streamQueryProcesses(std::move(remaining))) {
        const auto folder = analyzer.getProcPath() / std::to_string(process.pid);
        const auto locked = [&](const char* link) {
            char firstLetter = 0;
            return ::readlink((folder / link).c_str(), &firstLetter, 1) < 0 && errno == EACCES;
        };
        bool skipped = (executable && locked("exe")) || (cwd && locked("cwd"));
        if (!skipped && !hasUnknownPath(process)) { // The paths match, and only the descriptors are left.
            // Access to the directory and to the links inside it can differ.
            const auto access = Internal::ProcessDirectory::open(analyzer.getProcPath(), process.pid)
                .and_then([&](const auto& directory) {
                    return directory.anyOpenFile(analyzer.getProcPath(), [](const auto&) { return true; });
                });
            skipped = !access && access.error() == std::errc::permission_denied;
        }
        if (skipped) {
            notes << "Note: some processes were skipped. Reading these details needs root "
                         "(CAP_SYS_PTRACE, for descriptors also CAP_DAC_READ_SEARCH).\n";
            break;
        }
    }
    return socketFound;
}

constexpr int labelWidth = 20;
constexpr int kDefaultSystemSampleMs = 200;

class StreamFormatGuard {
public:
    explicit StreamFormatGuard(std::ostream& target)
        : stream(target),
          savedFlags(target.flags()),
          savedPrecision(target.precision()),
          savedWidth(target.width()) {}

    ~StreamFormatGuard() {
        stream.flags(savedFlags);
        stream.precision(savedPrecision);
        stream.width(savedWidth);
    }

    StreamFormatGuard(const StreamFormatGuard&) = delete;
    StreamFormatGuard& operator=(const StreamFormatGuard&) = delete;
    StreamFormatGuard(StreamFormatGuard&&) = delete;
    StreamFormatGuard& operator=(StreamFormatGuard&&) = delete;

private:
    std::ostream& stream;
    std::ios_base::fmtflags savedFlags;
    std::streamsize savedPrecision;
    std::streamsize savedWidth;
};

std::optional<winsize> windowSize() {
    winsize size{};
    if (::ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_row > 0 && size.ws_col > 0) return size;
    return std::nullopt;
}

std::optional<winsize> beginWatchFrame(bool firstFrame) {
    if (::isatty(STDOUT_FILENO) != 0) {
        // Clear the screen and go home. Without a flush, this arrives together with the report, so the screen does not flicker.
        // A message on stderr still comes behind it, because a write to cerr flushes cout first.
        std::cout << "\033[2J\033[H";
        return windowSize();
    }
    if (!firstFrame) std::cout << "\n";
    return std::nullopt;
}

std::size_t availableRows(const winsize& size, std::string_view messages) {
    std::size_t used = 1; // The last newline moves the cursor down one more row.
    if (::isatty(STDERR_FILENO) != 0) {
        for (const auto line : messages | std::views::split('\n')) {
            used += (displayWidth(std::string_view(line)) + size.ws_col - 1) / size.ws_col;
        }
    }
    return size.ws_row > used ? size.ws_row - used : 0;
}

// Prints one frame, or with --watch one after the other until one fails, the output closes, or --iterations is reached.
int repeatFrames(const ParsedArguments& args, const auto& printFrame) {
    int remaining = args.iterations.value_or(0); // 0: no limit
    bool matched = false;
    for (bool firstFrame = true;; firstFrame = false) {
        const auto start = std::chrono::steady_clock::now();
        const int rc = printFrame(firstFrame);
        if (!args.watchIntervalSeconds || (rc != ExitStatus::ok && rc != ExitStatus::noMatch)) return rc;
        if (rc == ExitStatus::ok) matched = true;
        if (remaining == 1) return matched ? ExitStatus::ok : ExitStatus::noMatch;
        if (remaining > 1) --remaining;
        std::cout.flush();
        if (!std::cout) return ExitStatus::error;
        std::this_thread::sleep_until(start + std::chrono::seconds(*args.watchIntervalSeconds));
    }
}

// Names every section that cannot be read and remembers whether any worked and whether any failed.
struct SectionCheck {
    std::optional<int> pid = std::nullopt;
    std::ostream& errors = std::cerr;
    bool anySucceeded = false;
    bool anyFailed = false;

    bool operator()(const auto& result, std::string_view section) {
        if (!result) {
            errors << "Error reading " << section;
            if (pid) errors << " of process " << *pid;
            errors << ": " << errorMessage(result.error()) << "\n";
            anyFailed = true;
            return false;
        }
        anySucceeded = true;
        return true;
    }
};

// Takes a sample beside the others or, where no thread can be started, when its result is read. The default policy of
// std::async does the same only at a thread limit, not in a container that answers with EPERM.
auto startSample(const auto& takeSample) {
    try {
        return std::async(std::launch::async, takeSample);
    } catch (const std::system_error&) {
        return std::async(std::launch::deferred, takeSample);
    }
}

std::string currentReportTime() {
    return utils::formatTimestamp(std::chrono::system_clock::now(), "%Y-%m-%dT%H:%M:%SZ").value_or("");
}

SystemReport readSystemReport(const ProcessAnalyzer& analyzer, int sampleMs) {
    const auto sample = std::chrono::milliseconds(sampleMs);
    auto cpuUsage = startSample([&] { return analyzer.getSystemCpuUsage(sample); });
    auto perCpuUsage = startSample([&] { return analyzer.getPerCpuUsage(sample); });
    auto networkRates = startSample([&] { return analyzer.getNetworkInterfaceRates(sample); });
    auto diskIoRates = startSample([&] { return analyzer.getSystemDiskIoRates(sample); });
    auto activityRates = startSample([&] { return analyzer.getSystemActivityRates(sample); });
    return {
        // These are read while the samples run, so a slow network mount costs no extra time.
        .info = analyzer.getSystemInfo(),
        .loadAverage = analyzer.getSystemLoadAverage(),
        .memory = analyzer.getSystemMemoryInfo(),
        .disks = analyzer.getSystemDiskUsage(),
        .network = analyzer.getNetworkInterfaceStats(),
        .diskIo = analyzer.getSystemDiskIoStats(),
        .activity = analyzer.getSystemActivityStats(),
        .cpuStats = analyzer.getSystemCpuStats(),
        .cpuUsage = cpuUsage.get(),
        .perCpuUsage = perCpuUsage.get(),
        .networkRates = networkRates.get(),
        .diskIoRates = diskIoRates.get(),
        .activityRates = activityRates.get(),
    };
}

int printSystemJson(const SystemReport& report, std::string_view reportTime = {}, bool oneLine = false) {
    std::vector<std::string> members;
    auto quote = [](std::string_view s) { return "\"" + jsonEscape(s) + "\""; };
    SectionCheck check;

    const auto addSection = [&](const auto& result, std::string_view section, const auto& print) {
        if (!check(result, section)) return;
        auto s = Internal::textStream();
        print(s, *result);
        members.push_back(s.str());
    };
    const auto addList = [&](const auto& result, std::string_view section, std::string_view key, const auto& printRow) {
        addSection(result, section, [&](std::ostream& s, const auto& rows) {
            s << '"' << key << "\": [";
            for (std::string_view separator; const auto& row : rows) {
                s << std::exchange(separator, ", ");
                printRow(s, row);
            }
            s << ']';
        });
    };

    if (!reportTime.empty()) members.push_back("\"report_time\": " + quote(reportTime));
    addSection(report.info, "system information", [&](std::ostream& s, const auto& r) {
        s << R"("system_info": {"hostname": )" << quote(r.hostname)
          << ", \"os_name\": " << quote(r.osName)
          << ", \"kernel_version\": " << quote(r.kernelVersion)
          << ", \"uptime_seconds\": "
          << std::chrono::duration_cast<std::chrono::seconds>(r.uptime).count() << "}";
    });
    addSection(report.loadAverage, "load average", [](std::ostream& s, const auto& r) {
        s << R"("load_average": {"one": )" << r.oneMin << ", \"five\": " << r.fiveMin
          << ", \"fifteen\": " << r.fifteenMin << "}";
    });
    addSection(report.cpuUsage, "CPU usage", [](std::ostream& s, const auto& r) {
        s << "\"cpu_usage_percent\": " << r.cpuPercentage << ", \"cpu_iowait_percent\": " << r.ioWaitPercentage
          << ", \"cpu_steal_percent\": " << r.stealPercentage;
    });
    addSection(report.perCpuUsage, "per-CPU usage", [](std::ostream& s, const auto& r) {
        s << "\"per_cpu\": [";
        for (std::string_view separator; const auto& c : r.cpuUsages) {
            s << std::exchange(separator, ", ")
              << "{\"cpu_id\": " << c.cpuId << ", \"usage_percent\": " << c.cpuPercentage << "}";
        }
        s << "]";
    });
    addSection(report.cpuStats, "CPU time counters", [](std::ostream& s, const auto& r) {
        s << R"("cpu_ticks": {"user": )" << r.user << ", \"nice\": " << r.nice
          << ", \"system\": " << r.system << ", \"idle\": " << r.idle << ", \"iowait\": " << r.iowait
          << ", \"irq\": " << r.irq << ", \"softirq\": " << r.softirq << ", \"steal\": " << r.steal
          << ", \"guest\": " << r.guest << ", \"guest_nice\": " << r.guestNice << "}";
    });
    addSection(report.memory, "memory", [](std::ostream& s, const auto& r) {
        s << R"("memory_kb": {"total": )" << r.totalKB << ", \"free\": " << r.freeKB
          << ", \"available\": " << r.availableKB << ", \"buffers\": " << r.buffersKB
          << ", \"cached\": " << r.cachedKB << ", \"swap_total\": " << r.swapTotalKB
          << ", \"swap_free\": " << r.swapFreeKB << "}";
    });
    addList(report.disks, "disk usage", "disk_usage", [&](std::ostream& s, const auto& m) {
        s << "{\"mount_source\": " << quote(m.mountSource) << ", \"mount_point\": " << quote(m.mountPoint)
          << ", \"filesystem_type\": " << quote(m.filesystemType)
          << ", \"total_bytes\": " << m.totalSpaceBytes
          << ", \"free_bytes\": " << m.freeSpaceBytes
          << ", \"available_bytes\": " << m.availableSpaceBytes << "}";
    });
    addList(report.network, "network interfaces", "network_interfaces", [&](std::ostream& s, const auto& n) {
        s << "{\"interface\": " << quote(n.interfaceName) << ", \"rx_bytes\": " << n.rxBytes
          << ", \"tx_bytes\": " << n.txBytes << ", \"rx_packets\": " << n.rxPackets
          << ", \"tx_packets\": " << n.txPackets << ", \"rx_errors\": " << n.rxErrors
          << ", \"tx_errors\": " << n.txErrors << ", \"rx_dropped\": " << n.rxDropped
          << ", \"tx_dropped\": " << n.txDropped << "}";
    });
    addList(report.networkRates, "network interface rates", "network_interface_rates", [&](std::ostream& s, const auto& n) {
        s << "{\"interface\": " << quote(n.interfaceName)
          << ", \"rx_bytes_per_sec\": " << n.rxBytesPerSec
          << ", \"tx_bytes_per_sec\": " << n.txBytesPerSec
          << ", \"rx_packets_per_sec\": " << n.rxPacketsPerSec
          << ", \"tx_packets_per_sec\": " << n.txPacketsPerSec << "}";
    });
    addList(report.diskIo, "disk I/O stats", "disk_io_stats", [&](std::ostream& s, const auto& d) {
        s << "{\"device\": " << quote(d.deviceName) << ", \"reads_completed\": " << d.readsCompleted
          << ", \"writes_completed\": " << d.writesCompleted << ", \"sectors_read\": " << d.sectorsRead
          << ", \"sectors_written\": " << d.sectorsWritten << ", \"reads_merged\": " << d.readsMerged
          << ", \"writes_merged\": " << d.writesMerged << ", \"read_time_ms\": " << d.readTimeMs
          << ", \"write_time_ms\": " << d.writeTimeMs << ", \"ios_in_progress\": " << d.ioInProgress
          << ", \"io_time_ms\": " << d.ioProgressMs << ", \"weighted_io_time_ms\": " << d.ioWeightedTimeMs << "}";
    });
    addList(report.diskIoRates, "disk I/O rates", "disk_io_rates", [&](std::ostream& s, const auto& d) {
        s << "{\"device\": " << quote(d.deviceName) << ", \"reads_per_sec\": " << d.readsPerSec
          << ", \"writes_per_sec\": " << d.writesPerSec
          << ", \"sectors_read_per_sec\": " << d.sectorsReadPerSec
          << ", \"sectors_written_per_sec\": " << d.sectorsWrittenPerSec << "}";
    });
    addSection(report.activity, "system activity", [](std::ostream& s, const auto& r) {
        s << R"("system_activity": {"context_switches": )" << r.contextSwitches
          << ", \"interrupts\": " << r.interruptsTotal << ", \"forks\": " << r.processesForked << "}";
    });
    addSection(report.activityRates, "system activity rates", [](std::ostream& s, const auto& r) {
        s << R"("system_activity_rates": {"context_switches_per_sec": )" << r.contextSwitchesPerSec
          << ", \"interrupts_per_sec\": " << r.interruptsPerSec
          << ", \"forks_per_sec\": " << r.processForkRate << "}";
    });

    if (!check.anySucceeded) {
        return ExitStatus::error;
    }
    if (oneLine) std::cout << "{" << utils::join(members, ", ") << "}\n";
    else std::cout << "{\n  " << utils::join(members, ",\n  ") << "\n}\n";
    return ExitStatus::ok;
}

// The first row holds the headings. A column grows with its longest entry.
void printCounterTable(std::ostream& out, const std::vector<std::vector<std::string>>& table,
                       std::size_t nameWidth, std::size_t numberWidth) {
    std::vector<std::size_t> widths(table.front().size(), numberWidth);
    for (const auto& row : table) {
        nameWidth = std::max(nameWidth, displayWidth(escapeForTerminal(row.front())));
        for (std::size_t i = 1; i < row.size(); ++i) widths[i] = std::max(widths[i], row[i].size());
    }
    std::size_t lineWidth = nameWidth;
    for (std::size_t i = 1; i < widths.size(); ++i) lineWidth += widths[i] + 1;
    for (const auto& row : table) {
        out << paddedName(row.front(), nameWidth);
        for (std::size_t i = 1; i < row.size(); ++i) out << std::string(widths[i] - row[i].size() + 1, ' ') << row[i];
        out << '\n';
        if (&row == &table.front()) out << std::string(lineWidth, '-') << '\n';
    }
}

int printSystemText(const SystemReport& report, std::ostream& out, std::ostream& errors,
                    int sampleMs = kDefaultSystemSampleMs) {
    const StreamFormatGuard formatGuard(out);
    SectionCheck check{.errors = errors};
    // System info
    if (check(report.info, "system information")) {
        const auto& info = *report.info;
        out << "=== System Information ===\n";
        out << std::left << std::setw(labelWidth) << "Hostname:" << escapeForTerminal(info.hostname) << "\n";
        out << std::left << std::setw(labelWidth) << "OS:" << escapeForTerminal(info.osName) << "\n";
        out << std::left << std::setw(labelWidth) << "Kernel:" << escapeForTerminal(info.kernelVersion) << "\n";
        long long uptimeSecs = std::chrono::duration_cast<std::chrono::seconds>(info.uptime).count();
        std::string uptimeStr = utils::formatElapsedTime(uptimeSecs).value_or("N/A");
        out << std::left << std::setw(labelWidth) << "Uptime:" << uptimeStr << "\n";
    }
    // Load average
    if (check(report.loadAverage, "load average")) {
        const auto& avg = *report.loadAverage;
        out << "\n=== Load Average ===\n";
        out << std::left << std::setw(labelWidth) << "1 min:" << avg.oneMin << "\n";
        out << std::left << std::setw(labelWidth) << "5 min:" << avg.fiveMin << "\n";
        out << std::left << std::setw(labelWidth) << "15 min:" << avg.fifteenMin << "\n";
    }
    // CPU usage
    const bool hasCpuUsage = check(report.cpuUsage, "CPU usage");
    const bool hasPerCpu = check(report.perCpuUsage, "per-CPU usage");
    if (hasCpuUsage || (hasPerCpu && !report.perCpuUsage->cpuUsages.empty())) {
        out << "\n=== CPU Usage (" << sampleMs << " ms sample) ===\n";
        if (hasCpuUsage) {
            const auto& usage = *report.cpuUsage;
            for (const auto& [label, percentage] : {
                     std::pair{"Total:", usage.cpuPercentage},
                     {"I/O wait:", usage.ioWaitPercentage},
                     {"Steal:", usage.stealPercentage},
                 }) {
                out << std::left << std::setw(labelWidth) << label
                    << std::fixed << std::setprecision(1) << percentage << "%\n";
            }
        }
        if (hasPerCpu) {
            for (const auto& core : report.perCpuUsage->cpuUsages) {
                std::string label = "Core " + std::to_string(core.cpuId) + ":";
                out << std::left << std::setw(labelWidth) << label
                    << std::fixed << std::setprecision(1)
                    << core.cpuPercentage << "%\n";
            }
        }
    }
    // Memory
    if (check(report.memory, "memory")) {
        const auto& mem = *report.memory;
        constexpr unsigned long kbPerMib = 1024;
        out << "\n=== Memory (MiB) ===\n";
        out << std::left << std::setw(labelWidth) << "Total:" << mem.totalKB / kbPerMib << "\n";
        out << std::left << std::setw(labelWidth) << "Free:" << mem.freeKB / kbPerMib << "\n";
        out << std::left << std::setw(labelWidth) << "Available:" << mem.availableKB / kbPerMib
            << " (usable by new programs)\n";
        out << std::left << std::setw(labelWidth) << "Buffers:" << mem.buffersKB / kbPerMib << "\n";
        out << std::left << std::setw(labelWidth) << "Cached:" << mem.cachedKB / kbPerMib << "\n";
        if (mem.swapTotalKB > 0) {
            out << std::left << std::setw(labelWidth) << "Swap Total:" << mem.swapTotalKB / kbPerMib << "\n";
            out << std::left << std::setw(labelWidth) << "Swap Free:" << mem.swapFreeKB / kbPerMib << "\n";
        }
    }
    // Disk usage
    if (check(report.disks, "disk usage") && !report.disks->empty()) {
        out << "\n=== Disk Usage ===\n";
        printDiskTable(*report.disks, out);
    }
    constexpr std::size_t interfaceWidth = 15;
    constexpr std::size_t deviceWidth = 14;
    constexpr std::size_t counterWidth = 14;
    constexpr std::size_t byteRateWidth = 16;
    // Network interface stats
    if (check(report.network, "network interfaces") && !report.network->empty()) {
        std::vector<std::vector<std::string>> table{{"Interface", "RX Bytes", "TX Bytes", "RX Packets", "TX Packets"}};
        for (const auto& i : *report.network) {
            table.push_back({i.interfaceName, std::to_string(i.rxBytes), std::to_string(i.txBytes),
                             std::to_string(i.rxPackets), std::to_string(i.txPackets)});
        }
        out << "\n=== Network Interfaces ===\n";
        printCounterTable(out, table, interfaceWidth, counterWidth);
    }
    // Network interface rates
    if (check(report.networkRates, "network interface rates") && !report.networkRates->empty()) {
        std::vector<std::vector<std::string>> table{{"Interface", "RX bytes/s", "TX bytes/s"}};
        for (const auto& i : *report.networkRates) {
            table.push_back({i.interfaceName, std::format("{:.0f}", i.rxBytesPerSec), std::format("{:.0f}", i.txBytesPerSec)});
        }
        out << "\n=== Network Interface Rates (" << sampleMs << " ms sample) ===\n";
        printCounterTable(out, table, interfaceWidth, byteRateWidth);
    }
    // Disk I/O stats
    if (check(report.diskIo, "disk I/O stats") && !report.diskIo->empty()) {
        std::vector<std::vector<std::string>> table{{"Device", "Reads", "Writes", "Rd Sectors", "Wr Sectors"}};
        for (const auto& d : *report.diskIo) {
            table.push_back({d.deviceName, std::to_string(d.readsCompleted), std::to_string(d.writesCompleted),
                             std::to_string(d.sectorsRead), std::to_string(d.sectorsWritten)});
        }
        out << "\n=== Disk I/O Stats ===\n";
        printCounterTable(out, table, deviceWidth, counterWidth);
    }
    // Disk I/O rates
    if (check(report.diskIoRates, "disk I/O rates") && !report.diskIoRates->empty()) {
        std::vector<std::vector<std::string>> table{{"Device", "Reads/s", "Writes/s"}};
        for (const auto& d : *report.diskIoRates) {
            table.push_back({d.deviceName, std::format("{:.1f}", d.readsPerSec), std::format("{:.1f}", d.writesPerSec)});
        }
        out << "\n=== Disk I/O Rates (" << sampleMs << " ms sample) ===\n";
        printCounterTable(out, table, deviceWidth, counterWidth);
    }
    // System activity stats
    if (check(report.activity, "system activity")) {
        const auto& act = *report.activity;
        out << "\n=== System Activity ===\n";
        out << std::left << std::setw(labelWidth) << "Context Switches:" << act.contextSwitches << "\n";
        out << std::left << std::setw(labelWidth) << "Interrupts:" << act.interruptsTotal << "\n";
        out << std::left << std::setw(labelWidth) << "Forks:" << act.processesForked << "\n";
    }
    // System activity rates
    if (check(report.activityRates, "system activity rates")) {
        const auto& rates = *report.activityRates;
        out << "\n=== System Activity Rates (" << sampleMs << " ms sample) ===\n";
        out << std::left << std::setw(labelWidth) << "Context Switches/s:"
            << std::fixed << std::setprecision(1) << rates.contextSwitchesPerSec << "\n";
        out << std::left << std::setw(labelWidth) << "Interrupts/s:"
            << std::fixed << std::setprecision(1) << rates.interruptsPerSec << "\n";
        out << std::left << std::setw(labelWidth) << "Forks/s:"
            << std::fixed << std::setprecision(1) << rates.processForkRate << "\n";
    }
    return check.anySucceeded ? ExitStatus::ok : ExitStatus::error;
}

int runSystem(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    const int sampleMs = args.sampleDurationMs.value_or(kDefaultSystemSampleMs);
    return repeatFrames(args, [&](bool firstFrame) {
        const auto reportTime = args.outputFormat ? currentReportTime() : "";
        const auto report = readSystemReport(analyzer, sampleMs);
        if (args.outputFormat) return printSystemJson(report, reportTime, args.outputFormat == "ndjson");
        if (const auto size = args.watchIntervalSeconds ? beginWatchFrame(firstFrame) : std::nullopt) {
            auto text = Internal::textStream();
            auto errors = Internal::textStream();
            const int status = printSystemText(report, text, errors, sampleMs);
            std::cout << fitReport(text.view(), availableRows(*size, errors.view()), size->ws_col);
            if (!errors.view().empty()) std::cerr << errors.view();
            return status;
        }
        return printSystemText(report, std::cout, std::cerr, sampleMs);
    });
}

int repeatProcessFrames(const ParsedArguments& args, const ProcessAnalyzer& analyzer, const auto& writeReport) {
    const bool watchText = !args.outputFormat && args.watchIntervalSeconds;
    const bool repeatNotes = watchText && ::isatty(STDOUT_FILENO) != 0;
    std::set<std::string> notesShown;
    return repeatFrames(args, [&](bool firstFrame) {
        const auto reportTime = args.outputFormat ? currentReportTime() : "";
        const auto filter = makeProcessFilter(args, analyzer);
        if (!filter) {
            std::cerr << "Error reading process snapshot: " << errorMessage(filter.error()) << "\n";
            return ExitStatus::error;
        }
        auto out = Internal::textStream();
        auto notes = Internal::textStream();
        const int rc = writeReport(*filter, reportTime, out, notes);
        if (rc == ExitStatus::error) return rc;

        // Clearing the screen also clears the notes below the previous report.
        std::string messages;
        for (std::string note; std::getline(notes, note);) {
            if (repeatNotes || notesShown.insert(note).second) messages += note + '\n';
        }
        const auto size = watchText ? beginWatchFrame(firstFrame) : std::nullopt;
        if (size && !args.noTruncateCmdline) {
            std::cout << fitReport(out.view(), availableRows(*size, messages), size->ws_col, args.command == "top");
        } else {
            std::cout << out.view();
        }
        if (!messages.empty()) std::cerr << messages;
        if (args.outputFormat == "ndjson" && args.watchIntervalSeconds && out.view().empty()) {
            // An empty ranking writes no bytes, so a flush cannot detect a closed pipe.
            pollfd output{.fd = STDOUT_FILENO, .events = 0, .revents = 0};
            if (::poll(&output, 1, 0) > 0) {
                std::cout.setstate(std::ios::badbit);
                errno = output.revents == POLLNVAL ? EBADF : EPIPE;
                return ExitStatus::error;
            }
        }
        return rc;
    });
}

int runSummary(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    // Aggregate the selected processes into one-glance triage numbers
    // (count, by-state breakdown, zombies, total threads/memory) that
    // neither `system` (system metrics) nor `top` (ranking) reports.
    const bool asJson = args.outputFormat.has_value();
    return repeatProcessFrames(args, analyzer, [&](const ProcessFilter& filter, std::string_view reportTime,
                                                    std::ostream& out, std::ostream& notes) {
        const auto processes = analyzer.queryProcesses(filter);
        if (!processes) {
            std::cerr << "Error reading process snapshot: " << errorMessage(processes.error()) << "\n";
            return ExitStatus::error;
        }
        if (processes->empty() && reportEmptyProc(analyzer, "reading process snapshot")) {
            return ExitStatus::error;
        }
        auto summary = summarizeProcesses(*processes);
        summary.filtered = args.filtered;
        if (processes->empty()) summary.socketFound = explainNoMatch(args, filter, analyzer, notes);
        else if (asJson) summary.socketFound = findSocket(filter, analyzer);
        printProcessSummary(summary, asJson, reportTime, out);
        return processes->empty() ? ExitStatus::noMatch : ExitStatus::ok;
    });
}

int runTop(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    constexpr int kDefaultTopSampleMs = 500;
    constexpr int kDefaultTopCount = 15;
    constexpr int pidWidth = 8;
    constexpr int cpuWidth = 7;
    constexpr int ioWidth = 13;
    constexpr int separatorWidth = 3; // space after PID and two spaces before the extra columns
    const auto sample = std::chrono::milliseconds(args.sampleDurationMs.value_or(kDefaultTopSampleMs));
    const auto topCount = static_cast<std::size_t>(args.topCount.value_or(kDefaultTopCount));
    const bool asArray = args.outputFormat == "json";
    const bool ndjson = args.outputFormat == "ndjson";
    const bool asJson = asArray || ndjson;
    auto columns = args.selectedColumns;
    if (columns.empty()) columns.emplace_back("name");
    std::erase(columns, "pid");
    if (args.topByMem) std::erase(columns, "rss");
    // The stat file, which every ranking reads, has the name and the start of a process.
    const bool needDetails = std::ranges::any_of(columns, [](const auto& column) {
        return column != "name" && column != "start-ticks";
    });
    // The word stands in front, so that it stays readable when a narrow window cuts the heading.
    const auto* title = args.filtered ? "=== Top filtered processes by " : "=== Top processes by ";
    int metricWidth = cpuWidth;
    if (args.topByMem) metricWidth = ioWidth;
    else if (args.topByIo) metricWidth = (2 * (ioWidth + 1)) + cpuWidth;
    // The window at whose edge a frame is cut, if there is one.
    const auto frameWindow = [&] {
        return args.watchIntervalSeconds && !args.noTruncateCmdline ? windowSize() : std::nullopt;
    };
    const auto widthOfFields = [&](const std::optional<winsize>& window) {
        const int screenWidth = window ? window->ws_col : 80;
        return static_cast<std::size_t>(std::max(screenWidth - pidWidth - metricWidth - separatorWidth, 0));
    };

    const auto runTopOnce = [&](const ProcessFilter& filter, std::string_view reportTime,
                                std::ostream& out, std::ostream& notes) {
        const auto beginObject = [&](std::size_t index, int pid) {
            if (asArray && index != 0) out << ", ";
            out << '{';
            if (ndjson) out << R"("report_time": ")" << reportTime << R"(", )";
            out << "\"pid\": " << pid;
        };
        const auto objectEnd = ndjson ? "}\n" : "}";
        if (args.topByMem) {
            const auto query = analyzer.queryProcesses(filter, ProcessSortField::rss, SortOrder::desc);
            if (!query) {
                std::cerr << "Error reading process snapshot: " << errorMessage(query.error()) << "\n";
                return ExitStatus::error;
            }
            const auto& procs = *query;
            if (procs.empty() && reportEmptyProc(analyzer, "reading process snapshot")) {
                return ExitStatus::error;
            }
            const std::size_t count = std::min(topCount, procs.size());
            if (asJson) {
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& p = procs[i];
                    beginObject(i, p.pid);
                    out << R"(, "rss_kb": )" << p.residentMemoryKB << topJsonFields(columns, p) << objectEnd;
                }
                return count == 0 ? ExitStatus::noMatch : ExitStatus::ok;
            }
            const auto fieldWidth = widthOfFields(frameWindow());
            out << title << "resident memory ===\n"
                << std::left << std::setw(pidWidth) << "PID"
                << ' ' << std::right << std::setw(ioWidth) << "RSS (KB)"
                << topTableFields(columns, fieldWidth) << "\n";
            for (std::size_t i = 0; i < count; ++i) {
                const auto& p = procs[i];
                out << std::left << std::setw(pidWidth) << p.pid
                    << ' ' << std::right << std::setw(ioWidth) << p.residentMemoryKB
                    << topTableFields(columns, fieldWidth, &p, args.noTruncateCmdline) << "\n";
            }
            return count == 0 ? ExitStatus::noMatch : ExitStatus::ok;
        }

        const auto samplingError = [&](const std::error_code& error) {
            std::cerr << "Error sampling process " << (args.topByIo ? "disk I/O" : "CPU usage")
                      << ": " << errorMessage(error) << "\n";
            return ExitStatus::error;
        };
        std::vector<std::pair<int, long long>> matches;
        std::vector<int> pids;
        Internal::ProcessRecordContext context{};
        if (args.filtered) {
            const auto query = Internal::queryProcesses(analyzer, filter, context,
                                                        ProcessSortField::pid, SortOrder::asc);
            if (!query) return samplingError(query.error());
            if (query->empty() && reportEmptyProc(analyzer, args.topByIo ? "sampling process disk I/O"
                                                                         : "sampling process CPU usage")) {
                return ExitStatus::error;
            }
            matches.reserve(query->size());
            pids.reserve(query->size());
            for (const auto& process : *query) {
                matches.emplace_back(process.pid, process.startTimeTicks);
                pids.push_back(process.pid);
            }
        } else {
            auto all = analyzer.getPids();
            if (!all) return samplingError(all.error());
            if (all->empty()) {
                printEmptyProcError(analyzer);
                return ExitStatus::error;
            }
            pids = std::move(*all);
        }

        const auto& procPath = analyzer.getProcPath();
        const auto mode = args.topByIo ? ProcessUsageMode::cpuAndIo : ProcessUsageMode::cpu;
        // A direct PID lookup can open a thread directory that a listing of /proc omits.
        auto usages = filter.pidFilter ? analyzer.getProcessUsage(pids, sample, mode)
            : Internal::sampleListedProcesses(procPath, pids, sample, mode);
        if (!usages) return samplingError(usages.error());
        if (args.topByIo) {
            std::ranges::stable_sort(*usages, std::ranges::greater{}, [](const ProcessUsage& u) {
                const auto total = static_cast<unsigned long long>(u.readBytesPerSec) + u.writeBytesPerSec;
                return std::pair{u.ioAvailable, total};
            });
        } else {
            std::ranges::stable_sort(*usages, std::ranges::greater{}, &ProcessUsage::cpuPercentage);
        }

        // A filter has already read the boot time and looked up the owners for this frame.
        if (needDetails && !args.filtered && !usages->empty()) {
            context = Internal::makeProcessRecordContext(analyzer);
        }
        const auto infoOf = [&](const ProcessUsage& usage) -> utils::Result<ProcessInfo> {
            const auto notFound = std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
            if (args.filtered && !std::ranges::binary_search(matches, std::pair{usage.pid, usage.startTimeTicks})) {
                return notFound;
            }
            if (needDetails) {
                context.currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
            }
            auto info = needDetails ? Internal::readProcessDetails(procPath, usage.pid, context)
                : Internal::ProcessDirectory::open(procPath, usage.pid)
                    .and_then([](const auto& directory) { return directory.readStat(); });
            if (!info) return std::unexpected(info.error());
            if (info->startTimeTicks != usage.startTimeTicks) return notFound;
            return info;
        };

        const auto window = frameWindow();
        auto fieldWidth = widthOfFields(window);
        // In a narrow window, the chosen columns go before the CPU share. The longest name has 11 letters more than its title.
        const bool showCpu = !args.topByIo || !window || displayWidth(topTableFields(columns, 0)) + 11 <= fieldWidth + 2;
        if (!showCpu) fieldWidth += cpuWidth + 1;
        const auto cpuField = [&](std::string_view text) {
            return showCpu ? std::format("{}{:>{}}", args.topByIo ? " " : "", text, cpuWidth) : "";
        };
        if (!asJson) {
            out << title << (args.topByIo ? "disk I/O" : "CPU") << " (" << sample.count() << " ms sample) ===\n"
                << std::left << std::setw(pidWidth) << "PID" << ' ' << std::right;
            if (args.topByIo) {
                out << std::setw(ioWidth) << "Read B/s" << ' ' << std::setw(ioWidth) << "Write B/s";
            }
            out << cpuField("CPU%") << topTableFields(columns, fieldWidth) << "\n";
        }
        const std::string unknownRate = asJson ? "null" : "N/A";
        std::size_t shown = 0;
        for (const auto& u : *usages) {
            if (shown == topCount) break;
            const auto info = infoOf(u);
            if (!info) {
                if (Internal::isResourceExhaustion(info.error())) return samplingError(info.error());
                continue;
            }
            const auto rateText = [&](long long rate) {
                return u.ioAvailable ? std::to_string(rate) : unknownRate;
            };
            if (asJson) {
                beginObject(shown, u.pid);
                if (args.topByIo) {
                    out << R"(, "read_bytes_per_sec": )" << rateText(u.readBytesPerSec)
                        << R"(, "write_bytes_per_sec": )" << rateText(u.writeBytesPerSec);
                }
                out << R"(, "cpu_percent": )" << u.cpuPercentage << topJsonFields(columns, *info) << objectEnd;
            } else {
                out << std::left << std::setw(pidWidth) << u.pid << ' ' << std::right;
                if (args.topByIo) {
                    out << std::setw(ioWidth) << rateText(u.readBytesPerSec)
                        << ' ' << std::setw(ioWidth) << rateText(u.writeBytesPerSec);
                }
                out << cpuField(std::format("{:.1f}", u.cpuPercentage))
                    << topTableFields(columns, fieldWidth, &*info, args.noTruncateCmdline) << "\n";
            }
            ++shown;
        }
        if (args.topByIo && !std::ranges::all_of(*usages, &ProcessUsage::ioAvailable)) {
            notes << "Note: some processes come last because their disk I/O cannot be read. "
                     "For those of other users, this needs root (CAP_SYS_PTRACE and CAP_DAC_READ_SEARCH).\n";
        }
        return shown == 0 ? ExitStatus::noMatch : ExitStatus::ok;
    };  // runTopOnce

    return repeatProcessFrames(args, analyzer, [&](const ProcessFilter& filter, std::string_view reportTime,
                                                    std::ostream& out, std::ostream& notes) {
        if (asArray) out << '[';
        // A single report by memory needs no sample, and it can list every process with its whole command line.
        auto& target = args.topByMem && !asArray && !args.watchIntervalSeconds ? std::cout : out;
        const int rc = runTopOnce(filter, reportTime, target, notes);
        if (asArray) out << "]\n";
        if (rc == ExitStatus::noMatch) explainNoMatch(args, filter, analyzer, notes);
        return rc;
    });
}

void printProcesses(const ParsedArguments& args, const std::vector<ProcessInfo>& processesToDisplay) {
    // Determine columns for output
    std::vector<std::string> columns = args.selectedColumns;
    if (columns.empty() && args.outputFormat != "tree") {
        columns = getDefaultColumnsForTable(args.command == "list" && !args.briefMode);
    }

    // Output formatting
    if (args.singleField) {
        // Raw scalar mode: one field value per process per line, nothing else
        // (no header, no "no processes" notice) so the output pipes cleanly.
        printProcessField(processesToDisplay, *args.singleField);
    } else if (args.outputFormat == "csv") {
        printProcessCsv(processesToDisplay, columns);
    } else if (args.outputFormat == "json") {
        printProcessJson(processesToDisplay, columns);
    } else if (args.outputFormat == "ndjson") {
        printProcessNdjson(processesToDisplay, columns);
    } else if (processesToDisplay.empty()) {
        std::cout << "No processes found matching criteria.\n";
    } else if (args.outputFormat == "vertical") {
        for (size_t i = 0; i < processesToDisplay.size(); ++i) {
            printVerticalProcessDetails(processesToDisplay[i]);
            if (i + 1 < processesToDisplay.size()) {
                std::cout << "\n";
            }
        }
    } else if (args.outputFormat == "tree") {
        printProcessForest(processesToDisplay, args.noTruncateCmdline, std::move(columns));
    } else {
        printProcessTable(processesToDisplay, columns, args.noTruncateCmdline);
    }
}

int runList(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    const auto filter = makeProcessFilter(args, analyzer);
    auto processesResult = filter.and_then([&](const ProcessFilter& criteria) {
        return analyzer.queryProcesses(criteria, args.sortBy.value_or(ProcessSortField::pid), args.sortOrder);
    });
    if (!processesResult) {
        std::cerr << "Error listing processes: " << errorMessage(processesResult.error()) << "\n";
        return ExitStatus::error;
    }
    if (processesResult->empty() && reportEmptyProc(analyzer, "listing processes")) {
        return ExitStatus::error;
    }
    if (args.topCount && std::cmp_greater(processesResult->size(), *args.topCount)) {
        processesResult->resize(*args.topCount);
    }
    printProcesses(args, *processesResult);
    if (processesResult->empty()) {
        explainNoMatch(args, *filter, analyzer);
        return ExitStatus::noMatch;
    }
    return ExitStatus::ok;
}

utils::Result<std::vector<ProcessInfo>> readAncestors(const ProcessAnalyzer& analyzer, const ProcessInfo& process) {
    std::vector<ProcessInfo> ancestors;
    std::set<pid_t> visited{process.pid};
    auto context = Internal::makeProcessRecordContext(analyzer);
    for (;;) {
        const auto& child = ancestors.empty() ? process : ancestors.back();
        if (child.ppid == 0 || !visited.insert(child.ppid).second) break;
        auto parent = Internal::readProcessDetails(analyzer.getProcPath(), child.ppid, context);
        if (!parent) {
            const auto error = parent.error();
            if (error == std::errc::no_such_process || error == std::errc::permission_denied) break;
            return std::unexpected(error);
        }
        // A later start means the parent PID has changed hands.
        if (parent->startTimeTicks > child.startTimeTicks) break;
        ancestors.push_back(std::move(*parent));
    }
    return ancestors;
}

void printRelatives(const std::vector<ProcessInfo>& processes, bool ancestors) {
    if (processes.empty()) {
        std::cout << (ancestors ? "\nNo ancestors found.\n" : "\nNo children found.\n");
        return;
    }
    std::cout << (ancestors ? "\nAncestors:\n" : "\nChildren:\n");
    printProcessTable(processes, getDefaultColumnsForTable(false), /*noTruncateCmdline=*/false);
}

void printDescendants(const ProcessInfo& root, std::vector<ProcessInfo> descendants, bool noTruncateCmdline) {
    if (descendants.empty()) {
        std::cout << "\nNo descendants found.\n";
        return;
    }
    std::cout << "\nDescendants:\n";
    descendants.insert(descendants.begin(), root);
    printProcessForest(descendants, noTruncateCmdline, {"pid", "user", "state", "rss"});
}

void printOpenFiles(const std::vector<OpenFileDescriptorInfo>& fds) {
    if (fds.empty()) {
        std::cout << "\nNo open files found.\n";
        return;
    }
    std::cout << "\nOpen Files:\n";
    for (const auto& fdInfo : fds) {
        std::cout << "  fd " << std::setw(3) << fdInfo.fd << ": "
                  << escapeForTerminal(fdInfo.path);
        if (fdInfo.sizeBytes) std::cout << ", " << *fdInfo.sizeBytes << " B";
        std::cout << "\n";
    }
}

// "127.0.0.1:8080" or "[::1]:8080"; port 0 stands for any port.
std::string formatEndpoint(const std::string& address, uint16_t port) {
    const std::string host = address.contains(':') ? "[" + address + "]" : address;
    return host + ":" + (port == 0 ? "*" : std::to_string(port));
}

void printNetworkConnections(const std::vector<NetworkConnection>& conns) {
    if (conns.empty()) {
        std::cout << "\nNo network connections found.\n";
        return;
    }
    // IPv4 needs up to 21 characters and IPv6 up to 47, so the columns fit what is there.
    auto localWidth = std::string_view("Local Address").size();
    auto remoteWidth = std::string_view("Remote Address").size();
    for (const auto& conn : conns) {
        localWidth = std::max(localWidth, formatEndpoint(conn.localAddress, conn.localPort).size());
        remoteWidth = std::max(remoteWidth, formatEndpoint(conn.remoteAddress, conn.remotePort).size());
    }
    const auto printRow = [&](std::string_view protocol, std::string_view local, std::string_view remote,
                              std::string_view state) {
        std::cout << std::format("  {:<8} {:<{}} {:<{}} {}\n", protocol, local, localWidth, remote, remoteWidth, state);
    };
    constexpr std::size_t otherWidth = 22; // protocol, state and the blanks between the columns
    std::cout << "\nNetwork Connections:\n";
    printRow("Proto", "Local Address", "Remote Address", "State");
    std::cout << "  " << std::string(localWidth + remoteWidth + otherWidth, '-') << "\n";
    for (const auto& conn : conns) {
        printRow(conn.protocol, formatEndpoint(conn.localAddress, conn.localPort),
                 formatEndpoint(conn.remoteAddress, conn.remotePort), conn.state);
    }
}

void printThreads(const std::vector<ThreadInfo>& threads) {
    constexpr std::string_view row = "  {:<8} {:<5} {:<12} {:<12} {}\n";
    constexpr int separatorWidth = 57;
    const auto formatTime = [](long long ticks) {
        return formatCpuSeconds(static_cast<unsigned long long>(ticks)).value_or("N/A");
    };
    std::cout << "\nThreads:\n"
              << std::format(row, "TID", "State", "User (s)", "Kernel (s)", "Name")
              << "  " << std::string(separatorWidth, '-') << "\n";
    for (const auto& thread : threads) {
        std::cout << std::format(row, thread.tid, escapeForTerminal(thread.state), formatTime(thread.cpuUserTimeTicks),
                                 formatTime(thread.cpuKernelTimeTicks), escapeForTerminal(thread.name));
    }
}

void printEnvironment(const std::vector<std::string>& env) {
    if (env.empty()) {
        std::cout << "\nNo environment variables found.\n";
        return;
    }
    std::cout << "\nEnvironment Variables:\n";
    for (const auto& entry : env) {
        std::cout << "  " << escapeForTerminal(entry) << "\n";
    }
}

void printMemoryMaps(const std::vector<MemoryMapInfo>& maps) {
    if (maps.empty()) {
        std::cout << "\nNo memory maps found.\n";
        return;
    }
    // Two 64-bit hex addresses separated by '-' span up to 33 chars.
    constexpr int addrWidth = 33;
    constexpr int permWidth = 6;
    constexpr int separatorWidth = 74;
    std::cout << "\nMemory Maps:\n";
    std::cout << "  " << std::left << std::setw(addrWidth) << "Address Range"
              << ' ' << std::setw(permWidth) << "Perms" << " Pathname\n";
    std::cout << "  " << std::string(separatorWidth, '-') << "\n";
    for (const auto& map : maps) {
        std::cout << "  " << std::left << std::setw(addrWidth) << std::format("{:x}-{:x}", map.startAddress, map.endAddress)
                  << ' ' << std::setw(permWidth) << escapeForTerminal(map.permissions)
                  << ' ' << escapeForTerminal(map.pathname) << "\n";
    }
}

void printResourceLimits(const ResourceLimitInfo& info) {
    if (info.limits.empty()) {
        std::cout << "\nNo resource limits found.\n";
        return;
    }
    constexpr int resourceWidth = 25;
    constexpr int limitWidth = 20;
    constexpr int longestUnitWidth = 9;
    constexpr int separatorWidth = resourceWidth + (2 * limitWidth) + 3 + longestUnitWidth;
    std::cout << "\nResource Limits:\n";
    std::cout << "  " << std::left << std::setw(resourceWidth) << "Limit"
              << ' ' << std::setw(limitWidth) << "Soft Limit"
              << ' ' << std::setw(limitWidth) << "Hard Limit"
              << " Units\n";
    std::cout << "  " << std::string(separatorWidth, '-') << "\n";
    for (const auto& lim : info.limits) {
        std::cout << "  " << std::left << std::setw(resourceWidth) << escapeForTerminal(lim.resource)
                  << ' ' << std::setw(limitWidth) << escapeForTerminal(lim.softLimit)
                  << ' ' << std::setw(limitWidth) << escapeForTerminal(lim.hardLimit)
                  << ' ' << escapeForTerminal(lim.units) << "\n";
    }
}

void printCgroupInfo(const CgroupInfo& info) {
    if (info.entries.empty()) {
        std::cout << "\nNo cgroup entries found.\n";
        return;
    }
    std::cout << "\nCgroup Membership:\n";
    for (const auto& entry : info.entries) {
        std::cout << "  " << entry.id << ":"
                  << escapeForTerminal(entry.controllers) << ":"
                  << escapeForTerminal(entry.path) << "\n";
    }
}

void printAffinity(const CpuSet& affinity) {
    const auto& cpus = affinity.cpus;
    std::cout << "\nCPU Affinity:\n  ";
    for (std::size_t i = 0; i < cpus.size(); ++i) {
        if (i != 0) { std::cout << ", "; }
        std::cout << cpus[i];
    }
    std::cout << "\n";
}

// A section can belong to a different process if the PID was reused during the read.
std::error_code checkSectionOwner(const ProcessAnalyzer& analyzer, const ProcessInfo& process) {
    const auto current = Internal::ProcessDirectory::open(analyzer.getProcPath(), process.pid)
        .and_then([](const auto& directory) { return directory.readStat(); });
    if (!current) return current.error();
    if (current->startTimeTicks != process.startTimeTicks) {
        return utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    }
    return {};
}

bool printPerformance(const ProcessAnalyzer& analyzer, const ProcessInfo& process, int perfDurationMs) {
    auto result = analyzer.getProcessUsage({process.pid}, std::chrono::milliseconds(perfDurationMs));
    if (result && (result->empty() || result->front().startTimeTicks != process.startTimeTicks)) {
        // The sampler also skips processes whose stat it cannot read.
        const auto error = result->empty() ? checkSectionOwner(analyzer, process) : std::error_code{};
        result = std::unexpected(error ? error : utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    }
    if (!SectionCheck{.pid = process.pid}(result, "performance")) return false;

    const auto& usage = result->front();
    std::cout << "\nPerformance (" << perfDurationMs << " ms sample):\n";
    std::cout << std::format("  CPU:         {:.1f}%\n", usage.cpuPercentage);
    if (usage.ioAvailable) {
        std::cout << "  Read:        " << usage.readBytesPerSec << " bytes/s\n";
        std::cout << "  Write:       " << usage.writeBytesPerSec << " bytes/s\n";
    } else {
        std::cout << "  I/O:         N/A\n";
    }
    return true;
}

int runShow(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value()) {
        std::cerr << "Internal error: PID expected.\n";
        return ExitStatus::error;
    }
    int targetPid = *args.pid;

    auto infoResult = analyzer.getProcessDetails(targetPid);
    if (!infoResult) {
        if (infoResult.error() == std::errc::no_such_process) {
            std::cerr << "Error: no process with PID " << targetPid << ".\n";
            return ExitStatus::noMatch;
        }
        std::cerr << "Error reading process " << targetPid << ": " << errorMessage(infoResult.error()) << "\n";
        return ExitStatus::error;
    }

    // The vertical report is the default and the only output with sections.
    if (args.selectedColumns.empty() && !args.singleField && args.outputFormat.value_or("vertical") == "vertical") {
        SectionCheck check{.pid = targetPid};
        const auto section = [&](bool requested, auto read, std::string_view name, auto print) {
            if (!requested) return;
            auto result = std::invoke(read, analyzer, targetPid);
            if (const auto error = checkSectionOwner(analyzer, *infoResult)) result = std::unexpected(error);
            if (check(result, name)) print(std::move(*result));
        };
        printVerticalProcessDetails(*infoResult);
        section(args.showAncestors, [&](const auto& source, int) { return readAncestors(source, *infoResult); },
                "ancestors", [](const auto& rows) { printRelatives(rows, true); });
        section(args.showChildren, &ProcessAnalyzer::getChildProcesses, "children",
                [](const auto& rows) { printRelatives(rows, false); });
        section(args.showDescendants, &ProcessAnalyzer::getAllDescendantProcesses, "descendants",
                [&](auto descendants) { printDescendants(*infoResult, std::move(descendants), args.noTruncateCmdline); });
        section(args.showOpenFiles, &ProcessAnalyzer::getProcessOpenFileDetails, "open files", printOpenFiles);
        section(args.showNetworkConnections, &ProcessAnalyzer::getNetworkConnections, "network connections",
                printNetworkConnections);
        section(args.showThreads, &ProcessAnalyzer::getProcessThreads, "threads", printThreads);
        section(args.showEnv, &ProcessAnalyzer::getProcessEnvironment, "environment", printEnvironment);
        section(args.showMemoryMaps, &ProcessAnalyzer::getProcessMemoryMaps, "memory maps", printMemoryMaps);
        section(args.showLimits, &ProcessAnalyzer::getProcessResourceLimits, "resource limits", printResourceLimits);
        section(args.showCgroupInfo, &ProcessAnalyzer::getProcessCgroupInfo, "cgroup info", printCgroupInfo);
        section(args.showAffinity, readUsableCpus, "CPU affinity", printAffinity);
        // The other sections do not have to wait for the sample.
        if (args.showPerf) std::cout.flush();
        const bool perfOk = !args.showPerf || printPerformance(analyzer, *infoResult, args.perfDurationMs);
        return perfOk && !check.anyFailed ? ExitStatus::ok : ExitStatus::error;
    }
    // Otherwise, add to list for table/csv/json output
    std::vector<ProcessInfo> processesToDisplay;
    processesToDisplay.push_back(std::move(*infoResult));
    printProcesses(args, processesToDisplay);
    return ExitStatus::ok;
}

int dispatchCommand(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (args.showHelp) {
        printUsage();
        return ExitStatus::ok;
    }
    if (args.showVersion) {
        std::cout << "processAnalyzer " PROCESS_ANALYZER_VERSION "\n";
        return ExitStatus::ok;
    }
    if (args.command == "signal") {
        return runSignal(args, analyzer);
    }
    if (args.command == "renice") {
        return runRenice(args, analyzer);
    }
    if (args.command == "affinity") {
        return runAffinity(args, analyzer);
    }
    if (args.command == "system") {
        return runSystem(args, analyzer);
    }
    if (args.command == "summary") {
        return runSummary(args, analyzer);
    }
    if (args.command == "top") {
        return runTop(args, analyzer);
    }
    if (args.command == "list" || args.command == "name" || args.command == "user") {
        return runList(args, analyzer);
    }
    if (args.command == "pid" || args.command == "show") {
        return runShow(args, analyzer);
    }
    return ExitStatus::usage; // The parser lets no other command through.
}

} // namespace

int printSystemReport(const SystemReport& report, bool asJson) {
    return asJson ? printSystemJson(report) : printSystemText(report, std::cout, std::cerr);
}

int runCommand(const ParsedArguments& args, ProcessAnalyzer& analyzer) {
    const StreamFormatGuard formatGuard(std::cout);
    errno = 0;
    const int result = dispatchCommand(args, analyzer);
    // Keep errno from an earlier write failure if stdout is already bad.
    if (std::cout) {
        errno = 0;
    }
    std::cout.flush();
    if (!std::cout) {
        const int writeError = errno;
        std::cerr << "Error: cannot write the output";
        if (writeError != 0) {
            std::cerr << ": " << std::generic_category().message(writeError);
        }
        std::cerr << '\n';
        return ExitStatus::error;
    }
    return result;
}

} // namespace process_analyzer
