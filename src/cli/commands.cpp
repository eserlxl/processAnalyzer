// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/commands.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <exception>
#include <future>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

#include "analyzer/core.h"
#include "analyzer/internal/filter_helpers.h"
#include "cli/args.h"
#include "cli/output.h"
#include "cli/summary.h"
#include "utils/string.h"
#include "utils/time.h"

namespace {

int runSignal(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.signalNumber.has_value()) {
        std::cerr << "Internal error: signal command requires a PID and a signal.\n";
        return 1;
    }
    auto result = analyzer.sendSignal(*args.pid, *args.signalNumber);
    if (!result) {
        std::cerr << "Error sending signal " << *args.signalNumber
                  << " to process " << *args.pid << ": "
                  << result.error().message() << "\n";
        return 1;
    }
    if (*args.signalNumber == 0) {
        std::cout << "Process " << *args.pid << " exists and can be signaled.\n";
    } else {
        std::cout << "Sent signal " << *args.signalNumber
                  << " to process " << *args.pid << ".\n";
    }
    return 0;
}

int runRenice(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.niceValue.has_value()) {
        std::cerr << "Internal error: renice command requires a PID and a nice value.\n";
        return 1;
    }
    auto result = analyzer.setProcessPriority(*args.pid, *args.niceValue);
    if (!result) {
        std::cerr << "Error setting nice value " << *args.niceValue
                  << " on process " << *args.pid << ": "
                  << result.error().message() << "\n";
        return 1;
    }
    std::cout << "Set nice value of the main thread of process " << *args.pid
              << " to " << *args.niceValue << ".\n";
    return 0;
}

int runAffinity(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value() || !args.affinityCpus.has_value()) {
        std::cerr << "Internal error: affinity command requires a PID and a CPU list.\n";
        return 1;
    }
    CpuSet desired{*args.affinityCpus};
    auto result = analyzer.setProcessCpuAffinity(*args.pid, desired);
    if (!result) {
        std::cerr << "Error setting CPU affinity on process " << *args.pid
                  << ": " << result.error().message() << "\n";
        return 1;
    }
    // The kernel leaves out CPUs that do not exist or that the process may not use.
    const auto effective = analyzer.getProcessCpuAffinity(*args.pid);
    if (!effective) {
        std::cerr << "Error reading back the new CPU affinity of process " << *args.pid
                  << ": " << effective.error().message() << "\n";
        return 1;
    }
    std::cout << "Set CPU affinity of the main thread of process " << *args.pid << " to";
    for (int cpu : effective->cpus) {
        std::cout << " " << cpu;
    }
    std::cout << ".\n";
    return 0;
}

ProcessFilter makeProcessFilter(const ParsedArguments& args) {
    ProcessFilter filter;
    filter.pidFilter = args.pid;
    if (args.name) {
        filter.customPredicate = [name = *args.name](const ProcessInfo& process) {
            return utils::containsIgnoreCase(process.name, name);
        };
    }
    if (args.nameRegexPattern) filter.nameRegex = compileFilterRegex(*args.nameRegexPattern);
    if (args.cmdlineRegexPattern) filter.cmdlineRegex = compileFilterRegex(*args.cmdlineRegexPattern);
    if (args.executablePathFilter) filter.executablePathContains = *args.executablePathFilter;
    if (args.executablePathRegexPattern) filter.executablePathRegex = compileFilterRegex(*args.executablePathRegexPattern);
    if (args.user) filter.userFilter = *args.user;
    if (args.ppidFilter) filter.ppidFilter = args.ppidFilter;
    filter.stateFilter = args.stateFilter;
    filter.minResidentMemoryKB = args.minRssKb;
    filter.maxResidentMemoryKB = args.maxRssKb;
    filter.minThreads = args.minThreads;
    filter.maxThreads = args.maxThreads;
    filter.uidFilter = args.uidFilter;
    if (args.cmdlineFilter) filter.cmdlineContains = *args.cmdlineFilter;
    filter.minVirtualMemoryKB = args.minVmKb;
    filter.maxVirtualMemoryKB = args.maxVmKb;
    filter.minPriority = args.minPriority;
    filter.maxPriority = args.maxPriority;
    if (args.networkPortFilter || args.networkRemotePort || args.networkRemoteAddrFilter ||
        args.networkRemoteAddrRegexPattern || args.networkProtocol || args.networkState) {
        ProcessFilter::NetworkFilterCriteria netCrit;
        netCrit.localPort = args.networkPortFilter;
        netCrit.remotePort = args.networkRemotePort;
        if (args.networkRemoteAddrFilter) netCrit.remoteAddressContains = *args.networkRemoteAddrFilter;
        if (args.networkRemoteAddrRegexPattern) netCrit.remoteAddressRegex = compileFilterRegex(*args.networkRemoteAddrRegexPattern);
        netCrit.protocol = args.networkProtocol;
        netCrit.state = args.networkState;
        filter.networkConnectionFilter = netCrit;
    }
    return filter;
}

constexpr int labelWidth = 20;
constexpr int kCpuSampleMs = 200;

class StreamFormatGuard {
public:
    explicit StreamFormatGuard(std::ostream& target)
        : stream(target),
          savedFlags(target.flags()),
          savedPrecision(target.precision()) {}

    ~StreamFormatGuard() {
        stream.flags(savedFlags);
        stream.precision(savedPrecision);
    }

    StreamFormatGuard(const StreamFormatGuard&) = delete;
    StreamFormatGuard& operator=(const StreamFormatGuard&) = delete;
    StreamFormatGuard(StreamFormatGuard&&) = delete;
    StreamFormatGuard& operator=(StreamFormatGuard&&) = delete;

private:
    std::ostream& stream;
    std::ios_base::fmtflags savedFlags;
    std::streamsize savedPrecision;
};

void beginWatchFrame(bool firstFrame) {
    if (::isatty(STDOUT_FILENO) != 0) {
        // Clear the screen and go home now, before a message on stderr can appear.
        std::cout << "\033[2J\033[H" << std::flush;
    } else if (!firstFrame) {
        std::cout << "\n";
    }
}

// Names every section that cannot be read and remembers whether any could.
struct SectionCheck {
    bool anySucceeded = false;

    bool operator()(const auto& result, std::string_view section) {
        if (!result) {
            std::cerr << "Error reading " << section << ": " << result.error().message() << "\n";
            return false;
        }
        anySucceeded = true;
        return true;
    }
};

int printSystemJson(const ProcessAnalyzer& analyzer) {
    const auto sampleDuration = std::chrono::milliseconds(kCpuSampleMs);
    // The five rate samples are independent /proc reads; run them
    // concurrently so the command waits one window, not five.
    auto fCpu       = std::async(std::launch::async, [&]{ return analyzer.getSystemCpuUsage(sampleDuration); });
    auto fPerCpu    = std::async(std::launch::async, [&]{ return analyzer.getPerCpuUsage(sampleDuration); });
    auto fNetRates  = std::async(std::launch::async, [&]{ return analyzer.getNetworkInterfaceRates(sampleDuration); });
    auto fDiskRates = std::async(std::launch::async, [&]{ return analyzer.getSystemDiskIoRates(sampleDuration); });
    auto fActRates  = std::async(std::launch::async, [&]{ return analyzer.getSystemActivityRates(sampleDuration); });
    std::vector<std::string> members;
    auto quote = [](std::string_view s) { return "\"" + jsonEscape(s) + "\""; };
    SectionCheck check;

    if (auto r = analyzer.getSystemInfo(); check(r, "system information")) {
        std::ostringstream s;
        s << R"("system_info": {"hostname": )" << quote(r->hostname)
          << ", \"os_name\": " << quote(r->osName)
          << ", \"kernel_version\": " << quote(r->kernelVersion)
          << ", \"uptime_seconds\": "
          << std::chrono::duration_cast<std::chrono::seconds>(r->uptime).count() << "}";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getSystemLoadAverage(); check(r, "load average")) {
        std::ostringstream s;
        s << R"("load_average": {"one": )" << r->oneMin << ", \"five\": " << r->fiveMin
          << ", \"fifteen\": " << r->fifteenMin << "}";
        members.push_back(s.str());
    }
    if (auto r = fCpu.get(); check(r, "CPU usage")) {
        std::ostringstream s;
        s << "\"cpu_usage_percent\": " << r->cpuPercentage;
        members.push_back(s.str());
    }
    if (auto r = fPerCpu.get(); check(r, "per-CPU usage")) {
        std::ostringstream s;
        s << "\"per_cpu\": [";
        for (std::size_t i = 0; i < r->cpuUsages.size(); ++i) {
            const auto& c = r->cpuUsages[i];
            if (i != 0) { s << ", "; }
            s << "{\"cpu_id\": " << c.cpuId << ", \"usage_percent\": " << c.cpuPercentage << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getSystemMemoryInfo(); check(r, "memory")) {
        std::ostringstream s;
        s << R"("memory_kb": {"total": )" << r->memTotal << ", \"free\": " << r->memFree
          << ", \"available\": " << r->memAvailable << ", \"buffers\": " << r->buffers
          << ", \"cached\": " << r->cached << ", \"swap_total\": " << r->swapTotal
          << ", \"swap_free\": " << r->swapFree << "}";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getSystemDiskUsage(); check(r, "disk usage")) {
        std::ostringstream s;
        s << "\"disk_usage\": [";
        for (std::size_t i = 0; i < r->size(); ++i) {
            const auto& m = (*r)[i];
            if (i != 0) { s << ", "; }
            s << "{\"device\": " << quote(m.device) << ", \"mount_point\": " << quote(m.mountPoint)
              << ", \"filesystem_type\": " << quote(m.filesystemType)
              << ", \"total_bytes\": " << m.totalSpaceBytes
              << ", \"free_bytes\": " << m.freeSpaceBytes
              << ", \"available_bytes\": " << m.availableSpaceBytes << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getNetworkInterfaceStats(); check(r, "network interfaces")) {
        std::ostringstream s;
        s << "\"network_interfaces\": [";
        for (std::size_t i = 0; i < r->size(); ++i) {
            const auto& n = (*r)[i];
            if (i != 0) { s << ", "; }
            s << "{\"interface\": " << quote(n.interfaceName) << ", \"rx_bytes\": " << n.rxBytes
              << ", \"tx_bytes\": " << n.txBytes << ", \"rx_packets\": " << n.rxPackets
              << ", \"tx_packets\": " << n.txPackets << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = fNetRates.get(); check(r, "network interface rates")) {
        std::ostringstream s;
        s << "\"network_interface_rates\": [";
        for (std::size_t i = 0; i < r->size(); ++i) {
            const auto& n = (*r)[i];
            if (i != 0) { s << ", "; }
            s << "{\"interface\": " << quote(n.interfaceName)
              << ", \"rx_bytes_per_sec\": " << n.rxBytesPerSec
              << ", \"tx_bytes_per_sec\": " << n.txBytesPerSec
              << ", \"rx_packets_per_sec\": " << n.rxPacketsPerSec
              << ", \"tx_packets_per_sec\": " << n.txPacketsPerSec << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getSystemDiskIoStats(); check(r, "disk I/O stats")) {
        std::ostringstream s;
        s << "\"disk_io_stats\": [";
        for (std::size_t i = 0; i < r->size(); ++i) {
            const auto& d = (*r)[i];
            if (i != 0) { s << ", "; }
            s << "{\"device\": " << quote(d.deviceName) << ", \"reads_completed\": " << d.readsCompleted
              << ", \"writes_completed\": " << d.writesCompleted << ", \"sectors_read\": " << d.sectorsRead
              << ", \"sectors_written\": " << d.sectorsWritten << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = fDiskRates.get(); check(r, "disk I/O rates")) {
        std::ostringstream s;
        s << "\"disk_io_rates\": [";
        for (std::size_t i = 0; i < r->size(); ++i) {
            const auto& d = (*r)[i];
            if (i != 0) { s << ", "; }
            s << "{\"device\": " << quote(d.deviceName) << ", \"reads_per_sec\": " << d.readsPerSec
              << ", \"writes_per_sec\": " << d.writesPerSec
              << ", \"sectors_read_per_sec\": " << d.sectorsReadPerSec
              << ", \"sectors_written_per_sec\": " << d.sectorsWrittenPerSec << "}";
        }
        s << "]";
        members.push_back(s.str());
    }
    if (auto r = analyzer.getSystemActivityStats(); check(r, "system activity")) {
        std::ostringstream s;
        s << R"("system_activity": {"context_switches": )" << r->contextSwitches
          << ", \"interrupts\": " << r->interruptsTotal << ", \"forks\": " << r->processesForked << "}";
        members.push_back(s.str());
    }
    if (auto r = fActRates.get(); check(r, "system activity rates")) {
        std::ostringstream s;
        s << R"("system_activity_rates": {"context_switches_per_sec": )" << r->contextSwitchesPerSec
          << ", \"interrupts_per_sec\": " << r->interruptsPerSec
          << ", \"forks_per_sec\": " << r->processForkRate << "}";
        members.push_back(s.str());
    }

    if (!check.anySucceeded) {
        return 1;
    }
    std::cout << "{\n  " << utils::join(members, ",\n  ") << "\n}\n";
    return 0;
}

int printSystemReport(const ProcessAnalyzer& analyzer) {
    const StreamFormatGuard formatGuard(std::cout);
    // Launch the five independent rate samples concurrently so the report
    // waits a single 200 ms window instead of five sequential ones.
    const auto rateSample = std::chrono::milliseconds(kCpuSampleMs);
    auto fCpuUsage   = std::async(std::launch::async, [&]{ return analyzer.getSystemCpuUsage(rateSample); });
    auto fPerCpu     = std::async(std::launch::async, [&]{ return analyzer.getPerCpuUsage(rateSample); });
    auto fNetRates   = std::async(std::launch::async, [&]{ return analyzer.getNetworkInterfaceRates(rateSample); });
    auto fDiskRates  = std::async(std::launch::async, [&]{ return analyzer.getSystemDiskIoRates(rateSample); });
    auto fActRates   = std::async(std::launch::async, [&]{ return analyzer.getSystemActivityRates(rateSample); });
    SectionCheck check;
    // System info
    auto infoResult = analyzer.getSystemInfo();
    if (check(infoResult, "system information")) {
        const auto& info = *infoResult;
        std::cout << "=== System Information ===\n";
        std::cout << std::left << std::setw(labelWidth) << "Hostname:" << escapeForTerminal(info.hostname) << "\n";
        std::cout << std::left << std::setw(labelWidth) << "OS:" << escapeForTerminal(info.osName) << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Kernel:" << escapeForTerminal(info.kernelVersion) << "\n";
        long long uptimeSecs = std::chrono::duration_cast<std::chrono::seconds>(info.uptime).count();
        std::string uptimeStr = utils::formatElapsedTime(uptimeSecs).value_or("N/A");
        std::cout << std::left << std::setw(labelWidth) << "Uptime:" << uptimeStr << "\n";
    }
    // Load average
    auto loadResult = analyzer.getSystemLoadAverage();
    if (check(loadResult, "load average")) {
        const auto& avg = *loadResult;
        std::cout << "\n=== Load Average ===\n";
        std::cout << std::left << std::setw(labelWidth) << "1 min:" << avg.oneMin << "\n";
        std::cout << std::left << std::setw(labelWidth) << "5 min:" << avg.fiveMin << "\n";
        std::cout << std::left << std::setw(labelWidth) << "15 min:" << avg.fifteenMin << "\n";
    }
    // CPU usage (sampled over 200 ms)
    auto cpuUsageResult = fCpuUsage.get();
    auto perCpuResult   = fPerCpu.get();
    const bool hasCpuUsage = check(cpuUsageResult, "CPU usage");
    const bool hasPerCpu = check(perCpuResult, "per-CPU usage");
    if (hasCpuUsage || (hasPerCpu && !perCpuResult->cpuUsages.empty())) {
        std::cout << "\n=== CPU Usage (200 ms sample) ===\n";
        if (hasCpuUsage) {
            std::cout << std::left << std::setw(labelWidth) << "Total:"
                      << std::fixed << std::setprecision(1)
                      << cpuUsageResult->cpuPercentage << "%\n";
        }
        if (hasPerCpu) {
            for (const auto& core : perCpuResult->cpuUsages) {
                std::string label = "Core " + std::to_string(core.cpuId) + ":";
                std::cout << std::left << std::setw(labelWidth) << label
                          << std::fixed << std::setprecision(1)
                          << core.cpuPercentage << "%\n";
            }
        }
    }
    // Memory
    auto memResult = analyzer.getSystemMemoryInfo();
    if (check(memResult, "memory")) {
        const auto& mem = *memResult;
        constexpr unsigned long kbPerMib = 1024;
        std::cout << "\n=== Memory (MiB) ===\n";
        std::cout << std::left << std::setw(labelWidth) << "Total:" << mem.memTotal / kbPerMib << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Free:" << mem.memFree / kbPerMib << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Available:" << mem.memAvailable / kbPerMib << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Buffers:" << mem.buffers / kbPerMib << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Cached:" << mem.cached / kbPerMib << "\n";
        if (mem.swapTotal > 0) {
            std::cout << std::left << std::setw(labelWidth) << "Swap Total:" << mem.swapTotal / kbPerMib << "\n";
            std::cout << std::left << std::setw(labelWidth) << "Swap Free:" << mem.swapFree / kbPerMib << "\n";
        }
    }
    // Disk usage
    auto diskResult = analyzer.getSystemDiskUsage();
    if (check(diskResult, "disk usage") && !diskResult->empty()) {
        constexpr unsigned long long bytesPerGib = 1024ULL * 1024 * 1024;
        std::cout << "\n=== Disk Usage ===\n";
        constexpr int devWidth = 20;
        constexpr int mpWidth = 24;
        constexpr int numWidth = 10;
        std::cout << std::left << std::setw(devWidth) << "Device"
                  << ' ' << std::setw(mpWidth) << "Mount Point"
                  << ' ' << std::right << std::setw(numWidth) << "Total(GiB)"
                  << ' ' << std::setw(numWidth) << "Free(GiB)" << "\n";
        std::cout << std::string(devWidth + mpWidth + (numWidth * 2) + 3, '-') << "\n";
        for (const auto& mp : *diskResult) {
            std::cout << std::left << std::setw(devWidth) << escapeForTerminal(mp.device)
                      << ' ' << std::setw(mpWidth) << escapeForTerminal(mp.mountPoint)
                      << ' ' << std::right << std::setw(numWidth)
                      << std::fixed << std::setprecision(1)
                      << static_cast<double>(mp.totalSpaceBytes) / static_cast<double>(bytesPerGib)
                      << ' ' << std::setw(numWidth)
                      << static_cast<double>(mp.freeSpaceBytes) / static_cast<double>(bytesPerGib)
                      << "\n";
        }
    }
    // Network interface stats
    auto netIfResult = analyzer.getNetworkInterfaceStats();
    if (check(netIfResult, "network interfaces") && !netIfResult->empty()) {
        constexpr int ifNameWidth = 12;
        constexpr int numWidth = 14;
        std::cout << "\n=== Network Interfaces ===\n";
        std::cout << std::left << std::setw(ifNameWidth) << "Interface"
                  << ' ' << std::right << std::setw(numWidth) << "RX Bytes"
                  << ' ' << std::setw(numWidth) << "TX Bytes"
                  << ' ' << std::setw(numWidth) << "RX Packets"
                  << ' ' << std::setw(numWidth) << "TX Packets"
                  << "\n";
        std::cout << std::string(ifNameWidth + (numWidth * 4) + 4, '-') << "\n";
        for (const auto& iface : *netIfResult) {
            std::cout << std::left << std::setw(ifNameWidth) << escapeForTerminal(iface.interfaceName)
                      << ' ' << std::right << std::setw(numWidth) << iface.rxBytes
                      << ' ' << std::setw(numWidth) << iface.txBytes
                      << ' ' << std::setw(numWidth) << iface.rxPackets
                      << ' ' << std::setw(numWidth) << iface.txPackets
                      << "\n";
        }
    }
    // Network interface rates
    auto netRatesResult = fNetRates.get();
    if (check(netRatesResult, "network interface rates") && !netRatesResult->empty()) {
        constexpr int ifNameWidth = 12;
        constexpr int numWidth = 16;
        std::cout << "\n=== Network Interface Rates (" << kCpuSampleMs << " ms sample) ===\n";
        std::cout << std::left << std::setw(ifNameWidth) << "Interface"
                  << ' ' << std::right << std::setw(numWidth) << "RX bytes/s"
                  << ' ' << std::setw(numWidth) << "TX bytes/s"
                  << "\n";
        std::cout << std::string(ifNameWidth + (numWidth * 2) + 2, '-') << "\n";
        for (const auto& iface : *netRatesResult) {
            std::cout << std::left << std::setw(ifNameWidth) << escapeForTerminal(iface.interfaceName)
                      << ' ' << std::right << std::fixed << std::setprecision(0)
                      << std::setw(numWidth) << iface.rxBytesPerSec
                      << ' ' << std::setw(numWidth) << iface.txBytesPerSec
                      << "\n";
        }
    }
    // Disk I/O stats
    auto diskIoResult = analyzer.getSystemDiskIoStats();
    if (check(diskIoResult, "disk I/O stats") && !diskIoResult->empty()) {
        constexpr int devWidth = 14;
        constexpr int numWidth = 14;
        std::cout << "\n=== Disk I/O Stats ===\n";
        std::cout << std::left << std::setw(devWidth) << "Device"
                  << ' ' << std::right << std::setw(numWidth) << "Reads"
                  << ' ' << std::setw(numWidth) << "Writes"
                  << ' ' << std::setw(numWidth) << "Rd Sectors"
                  << ' ' << std::setw(numWidth) << "Wr Sectors"
                  << "\n";
        std::cout << std::string(devWidth + (numWidth * 4) + 4, '-') << "\n";
        for (const auto& dev : *diskIoResult) {
            std::cout << std::left << std::setw(devWidth) << escapeForTerminal(dev.deviceName)
                      << ' ' << std::right << std::setw(numWidth) << dev.readsCompleted
                      << ' ' << std::setw(numWidth) << dev.writesCompleted
                      << ' ' << std::setw(numWidth) << dev.sectorsRead
                      << ' ' << std::setw(numWidth) << dev.sectorsWritten
                      << "\n";
        }
    }
    // Disk I/O rates
    auto diskRatesResult = fDiskRates.get();
    if (check(diskRatesResult, "disk I/O rates") && !diskRatesResult->empty()) {
        constexpr int devWidth = 14;
        constexpr int numWidth = 14;
        std::cout << "\n=== Disk I/O Rates (" << kCpuSampleMs << " ms sample) ===\n";
        std::cout << std::left << std::setw(devWidth) << "Device"
                  << ' ' << std::right << std::setw(numWidth) << "Reads/s"
                  << ' ' << std::setw(numWidth) << "Writes/s"
                  << "\n";
        std::cout << std::string(devWidth + (numWidth * 2) + 2, '-') << "\n";
        for (const auto& dev : *diskRatesResult) {
            std::cout << std::left << std::setw(devWidth) << escapeForTerminal(dev.deviceName)
                      << ' ' << std::right << std::fixed << std::setprecision(1)
                      << std::setw(numWidth) << dev.readsPerSec
                      << ' ' << std::setw(numWidth) << dev.writesPerSec
                      << "\n";
        }
    }
    // System activity stats
    auto activityResult = analyzer.getSystemActivityStats();
    if (check(activityResult, "system activity")) {
        const auto& act = *activityResult;
        std::cout << "\n=== System Activity ===\n";
        std::cout << std::left << std::setw(labelWidth) << "Context Switches:" << act.contextSwitches << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Interrupts:" << act.interruptsTotal << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Forks:" << act.processesForked << "\n";
    }
    // System activity rates (live, sampled over kCpuSampleMs)
    auto activityRatesResult = fActRates.get();
    if (check(activityRatesResult, "system activity rates")) {
        const auto& rates = *activityRatesResult;
        std::cout << "\n=== System Activity Rates (" << kCpuSampleMs << " ms sample) ===\n";
        std::cout << std::left << std::setw(labelWidth) << "Context Switches/s:"
                  << std::fixed << std::setprecision(1) << rates.contextSwitchesPerSec << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Interrupts/s:"
                  << std::fixed << std::setprecision(1) << rates.interruptsPerSec << "\n";
        std::cout << std::left << std::setw(labelWidth) << "Forks/s:"
                  << std::fixed << std::setprecision(1) << rates.processForkRate << "\n";
    }
    return check.anySucceeded ? 0 : 1;
}

int runSystem(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    // Machine-readable JSON output for automation/diagnostics tooling.
    if (args.outputFormat == "json") {
        return printSystemJson(analyzer);
    }

    // --watch repeats the human-readable report until interrupted (Ctrl-C);
    // without it the body runs exactly once and returns immediately.
    const bool watchMode = args.watchIntervalSeconds.has_value();
    bool firstFrame = true;
    while (true) {
        if (watchMode) {
            beginWatchFrame(firstFrame);
            firstFrame = false;
        }
        const int rc = printSystemReport(analyzer);
        if (rc != 0 || !watchMode) {
            return rc;
        }
        std::cout.flush();
        if (!std::cout) {
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::seconds(*args.watchIntervalSeconds));
    }
}

int runSummary(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    // Aggregate the whole process population into one-glance triage numbers
    // (count, by-state breakdown, zombies, total threads/memory) that
    // neither `system` (system metrics) nor `top` (ranking) reports.
    auto snapResult = analyzer.snapshot();
    if (!snapResult) {
        std::cerr << "Error reading process snapshot: " << snapResult.error().message() << "\n";
        return 1;
    }
    printProcessSummary(summarizeProcesses(*snapResult), args.outputFormat == "json");
    return 0;
}

int runTop(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    const ProcessFilter filter = makeProcessFilter(args);
    constexpr int kTopSampleMs = 500;   // longer window than --perf for steadier rates
    constexpr int kDefaultTopCount = 15;
    constexpr int pidWidth = 8;
    constexpr int cpuWidth = 8;
    constexpr int ioWidth = 14;
    const auto sample = std::chrono::milliseconds(kTopSampleMs);
    const auto topCount = static_cast<std::size_t>(args.topCount.value_or(kDefaultTopCount));
    const bool asJson = (args.outputFormat == "json");

    auto nameOf = [&analyzer](int pid) -> std::string {
        if (auto details = analyzer.getProcessDetails(pid)) {
            return details->name;
        }
        return "?";
    };

    // When any static process filter is set, top ranks only matching
    // processes (mirroring list); an unfiltered top skips this entirely.
    // hasStaticProcessFilter centralizes the predicate so it stays in lockstep
    // with the ProcessFilter shared with list (the name/cmdline regex filters were
    // previously omitted from this gate and silently ignored by top).
    const bool topFiltering = hasStaticProcessFilter(args);
    // The CPU and I/O rankings carry only a pid, so resolve each
    // candidate's details once to evaluate the filter.
    auto pidPassesFilter = [&](int pid) -> bool {
        if (!topFiltering) { return true; }
        auto details = analyzer.getProcessDetails(pid);
        return details && Internal::passesStaticFilters(filter, *details);
    };

    // Render one frame of the ranking; --watch repeats this below.
    auto runTopOnce = [&] {
        const StreamFormatGuard formatGuard(std::cout);
        if (args.topByMem) {
            auto snapResult = analyzer.snapshot();
            if (!snapResult) {
                std::cerr << "Error reading process snapshot: " << snapResult.error().message() << "\n";
                return 1;
            }
            auto procs = std::move(*snapResult);
            if (topFiltering) {
                std::erase_if(procs, [&](const ProcessInfo& p) {
                    return !Internal::passesStaticFilters(filter, p);
                });
            }
            std::ranges::sort(procs, [](const ProcessInfo& a, const ProcessInfo& b) {
                return a.residentMemory > b.residentMemory;
            });
            const std::size_t count = std::min(topCount, procs.size());
            if (asJson) {
                std::ostringstream out;
                out << "[";
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& p = procs[i];
                    if (i != 0) { out << ", "; }
                    out << R"({"pid": )" << p.pid
                        << R"(, "resident_kb": )" << p.residentMemory
                        << R"(, "name": ")" << jsonEscape(p.name) << "\"}";
                }
                out << "]";
                std::cout << out.str() << "\n";
                return 0;
            }
            std::cout << "=== Top processes by resident memory ===\n";
            std::cout << std::left << std::setw(pidWidth) << "PID"
                      << ' ' << std::right << std::setw(ioWidth) << "RSS (KB)"
                      << "  " << std::left << "NAME" << "\n";
            for (std::size_t i = 0; i < count; ++i) {
                const auto& p = procs[i];
                std::cout << std::left << std::setw(pidWidth) << p.pid
                          << ' ' << std::right << std::setw(ioWidth) << p.residentMemory
                          << "  " << std::left << escapeForTerminal(p.name) << "\n";
            }
            return 0;
        }

        if (args.topByIo) {
            auto ioResult = analyzer.getAllProcessesDiskIoUsage(sample);
            if (!ioResult) {
                std::cerr << "Error sampling process disk I/O: " << ioResult.error().message() << "\n";
                return 1;
            }
            auto usages = std::move(*ioResult);
            if (topFiltering) {
                std::erase_if(usages, [&](const ProcessDiskIoUsage& u) {
                    return !pidPassesFilter(u.pid);
                });
            }
            // Processes that do not let us read their counters come last.
            std::ranges::stable_sort(usages, std::ranges::greater{}, [](const ProcessDiskIoUsage& u) {
                return std::pair{u.ioAvailable, u.readBytesPerSec + u.writeBytesPerSec};
            });
            const std::string unknownRate = asJson ? "null" : "N/A";
            const auto rateText = [&unknownRate](const ProcessDiskIoUsage& u, long long rate) {
                return u.ioAvailable ? std::to_string(rate) : unknownRate;
            };
            const std::size_t count = std::min(topCount, usages.size());
            if (asJson) {
                std::ostringstream out;
                out << "[";
                for (std::size_t i = 0; i < count; ++i) {
                    const auto& u = usages[i];
                    if (i != 0) { out << ", "; }
                    out << R"({"pid": )" << u.pid
                        << R"(, "read_bytes_per_sec": )" << rateText(u, u.readBytesPerSec)
                        << R"(, "write_bytes_per_sec": )" << rateText(u, u.writeBytesPerSec)
                        << R"(, "name": ")" << jsonEscape(nameOf(u.pid)) << "\"}";
                }
                out << "]";
                std::cout << out.str() << "\n";
                return 0;
            }
            std::cout << "=== Top processes by disk I/O (" << kTopSampleMs << " ms sample) ===\n";
            std::cout << std::left << std::setw(pidWidth) << "PID"
                      << ' ' << std::right << std::setw(ioWidth) << "Read B/s"
                      << ' ' << std::setw(ioWidth) << "Write B/s"
                      << "  " << std::left << "NAME" << "\n";
            for (std::size_t i = 0; i < count; ++i) {
                const auto& u = usages[i];
                std::cout << std::left << std::setw(pidWidth) << u.pid
                          << ' ' << std::right << std::setw(ioWidth) << rateText(u, u.readBytesPerSec)
                          << ' ' << std::setw(ioWidth) << rateText(u, u.writeBytesPerSec)
                          << "  " << std::left << escapeForTerminal(nameOf(u.pid)) << "\n";
            }
            return 0;
        }

        auto usageResult = analyzer.getAllProcessesCpuUsage(sample);
        if (!usageResult) {
            std::cerr << "Error sampling process CPU usage: " << usageResult.error().message() << "\n";
            return 1;
        }
        auto usages = std::move(*usageResult);
        if (topFiltering) {
            std::erase_if(usages, [&](const ProcessCpuUsage& u) {
                return !pidPassesFilter(u.pid);
            });
        }
        std::ranges::sort(usages, [](const ProcessCpuUsage& a, const ProcessCpuUsage& b) {
            return a.cpuPercentage > b.cpuPercentage;
        });
        const std::size_t count = std::min(topCount, usages.size());
        if (asJson) {
            std::ostringstream out;
            out << "[";
            for (std::size_t i = 0; i < count; ++i) {
                const auto& u = usages[i];
                if (i != 0) { out << ", "; }
                out << R"({"pid": )" << u.pid
                    << R"(, "cpu_percent": )" << u.cpuPercentage
                    << R"(, "name": ")" << jsonEscape(nameOf(u.pid)) << "\"}";
            }
            out << "]";
            std::cout << out.str() << "\n";
            return 0;
        }
        std::cout << "=== Top processes by CPU (" << kTopSampleMs << " ms sample) ===\n";
        std::cout << std::left << std::setw(pidWidth) << "PID"
                  << ' ' << std::right << std::setw(cpuWidth) << "CPU%"
                  << "  " << std::left << "NAME" << "\n";
        for (std::size_t i = 0; i < count; ++i) {
            const auto& u = usages[i];
            std::cout << std::left << std::setw(pidWidth) << u.pid
                      << ' ' << std::right << std::setw(cpuWidth) << std::fixed << std::setprecision(1)
                      << u.cpuPercentage
                      << "  " << std::left << escapeForTerminal(nameOf(u.pid)) << "\n";
        }
        return 0;
    };  // runTopOnce

    // JSON output and the default one-shot run render a single frame.
    if (asJson || !args.watchIntervalSeconds.has_value()) {
        return runTopOnce();
    }
    // --watch: refresh the ranking until interrupted (Ctrl-C).
    bool firstFrame = true;
    while (true) {
        beginWatchFrame(firstFrame);
        firstFrame = false;
        const int rc = runTopOnce();
        if (rc != 0) {
            return rc;
        }
        std::cout.flush();
        if (!std::cout) {
            return 1;
        }
        std::this_thread::sleep_for(std::chrono::seconds(*args.watchIntervalSeconds));
    }
}

void printProcesses(const ParsedArguments& args, const std::vector<ProcessInfo>& processesToDisplay) {
    // Determine columns for output
    std::vector<std::string> columns = args.selectedColumns;
    if (columns.empty()) {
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
        printProcessForest(processesToDisplay, args.noTruncateCmdline);
    } else {
        printProcessTable(processesToDisplay, columns, args.noTruncateCmdline);
    }
}

int runList(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    const ProcessFilter filter = makeProcessFilter(args);
    auto processesResult = analyzer.queryProcesses(filter, args.sortBy.value_or(ProcessSortField::pid), args.sortOrder);
    if (!processesResult) {
        std::cerr << "Error listing processes: " << processesResult.error().message() << "\n";
        return 1;
    }
    auto processesToDisplay = std::move(*processesResult);
    printProcesses(args, processesToDisplay);
    return 0;
}

void printChildren(const ProcessAnalyzer& analyzer, int targetPid, bool noTruncateCmdline) {
    auto childrenResult = analyzer.getChildProcesses(targetPid);
    if (childrenResult) {
        auto& children = *childrenResult;
        if (!children.empty()) {
            std::cout << "\nChildren:\n";
            printProcessTable(children, getDefaultColumnsForTable(false), noTruncateCmdline);
        } else {
            std::cout << "\nNo children found.\n";
        }
    } else {
        std::cerr << "\nError getting children: " << childrenResult.error().message() << "\n";
    }
}

void printDescendants(const ProcessAnalyzer& analyzer, int targetPid, bool noTruncateCmdline) {
    auto descendantsResult = analyzer.getAllDescendantProcesses(targetPid);
    if (descendantsResult) {
        auto& descendants = *descendantsResult;
        if (!descendants.empty()) {
            std::cout << "\nDescendants:\n";
            printProcessTable(descendants, getDefaultColumnsForTable(false), noTruncateCmdline);
        } else {
            std::cout << "\nNo descendants found.\n";
        }
    } else {
        std::cerr << "\nError getting descendants: " << descendantsResult.error().message() << "\n";
    }
}

bool printOpenFiles(const ProcessAnalyzer& analyzer, int targetPid) {
    try {
        auto fdsResult = analyzer.getProcessOpenFileDetails(targetPid);
        if (fdsResult) {
            auto& fds = *fdsResult;
            if (!fds.empty()) {
                std::cout << "\nOpen Files:\n";
                for (const auto& fdInfo : fds) {
                    std::cout << "  fd " << std::setw(3) << fdInfo.fd << ": "
                              << escapeForTerminal(fdInfo.path) << "\n";
                }
            } else {
                std::cout << "\nNo open files found.\n";
            }
            return true;
        }
        std::cerr << "\nError reading open files: " << fdsResult.error().message() << "\n";
        return false;
    } catch (const std::exception& e) {
        std::cerr << "Error reading open files: " << e.what() << "\n";
        return false;
    }
}

bool printNetworkConnections(const ProcessAnalyzer& analyzer, int targetPid) {
    try {
        auto connsResult = analyzer.getNetworkConnections(targetPid);
        if (connsResult) {
            auto& conns = *connsResult;
            if (!conns.empty()) {
                std::cout << "\nNetwork Connections:\n";
                // Header
                constexpr int colWidthProto = 8;
                constexpr int colWidthAddress = 28;
                constexpr int separatorWidth = 78;
                std::cout << "  " << std::left << std::setw(colWidthProto) << "Proto"
                          << ' ' << std::setw(colWidthAddress) << "Local Address"
                          << ' ' << std::setw(colWidthAddress) << "Remote Address"
                          << " State\n";
                std::cout << "  " << std::string(separatorWidth, '-') << "\n";
                for (const auto& conn : conns) {
                    std::cout << "  " << std::left
                              << std::setw(colWidthProto) << conn.protocol
                              << ' ' << std::setw(colWidthAddress) << conn.localAddress
                              << ' ' << std::setw(colWidthAddress) << conn.remoteAddress
                              << ' ' << conn.state << "\n";
                }
            } else {
                std::cout << "\nNo network connections found.\n";
            }
            return true;
        }
        std::cerr << "\nError reading network connections: " << connsResult.error().message() << "\n";
        return false;
    } catch (const std::exception& e) {
        std::cerr << "Error reading network connections: " << e.what() << "\n";
        return false;
    }
}

void printThreads(const ProcessAnalyzer& analyzer, int targetPid) {
    auto threadsResult = analyzer.getProcessThreads(targetPid);
    if (threadsResult) {
         auto& threads = *threadsResult;
         if (!threads.empty()) {
             std::cout << "\nThreads:\n";
             // Header and Loop
             constexpr int tidColumnWidth = 8;
             constexpr int threadSeparatorWidth = 30;
             std::cout << "  " << std::left << std::setw(tidColumnWidth) << "TID" << " Name\n";
             std::cout << "  " << std::string(threadSeparatorWidth, '-') << "\n";
             for(const auto& thread : threads) {
                 std::cout << "  " << std::left << std::setw(tidColumnWidth) << thread.tid
                           << ' ' << escapeForTerminal(thread.name) << "\n";
             }
         } else {
             std::cout << "\nNo threads found.\n";
         }
    } else {
        std::cerr << "\nError reading threads: " << threadsResult.error().message() << "\n";
    }
}

void printEnvironment(const ProcessAnalyzer& analyzer, int targetPid) {
    auto envResult = analyzer.getProcessEnvironment(targetPid);
    if (envResult) {
        auto& env = *envResult;
        if (!env.empty()) {
            std::cout << "\nEnvironment Variables:\n";
            for (const auto& entry : env) {
                std::cout << "  " << escapeForTerminal(entry) << "\n";
            }
        } else {
            std::cout << "\nNo environment variables found.\n";
        }
    } else {
        std::cerr << "\nError reading environment: " << envResult.error().message() << "\n";
    }
}

void printMemoryMaps(const ProcessAnalyzer& analyzer, int targetPid) {
    auto mapsResult = analyzer.getProcessMemoryMaps(targetPid);
    if (mapsResult) {
        auto& maps = *mapsResult;
        if (!maps.empty()) {
            // Two 64-bit hex addresses separated by '-' span up to 33 chars.
            constexpr int addrWidth = 33;
            constexpr int permWidth = 6;
            constexpr int separatorWidth = 74;
            std::cout << "\nMemory Maps:\n";
            std::cout << "  " << std::left << std::setw(addrWidth) << "Address Range"
                      << ' ' << std::setw(permWidth) << "Perms" << " Pathname\n";
            std::cout << "  " << std::string(separatorWidth, '-') << "\n";
            for (const auto& map : maps) {
                std::ostringstream range;
                range << std::hex << map.startAddress << "-" << map.endAddress;
                std::cout << "  " << std::left << std::setw(addrWidth) << range.str()
                          << ' ' << std::setw(permWidth) << escapeForTerminal(map.permissions)
                          << ' ' << escapeForTerminal(map.pathname) << "\n";
            }
        } else {
            std::cout << "\nNo memory maps found.\n";
        }
    } else {
        std::cerr << "\nError reading memory maps: " << mapsResult.error().message() << "\n";
    }
}

void printResourceLimits(const ProcessAnalyzer& analyzer, int targetPid) {
    auto limitsResult = analyzer.getProcessResourceLimits(targetPid);
    if (limitsResult) {
        auto& info = *limitsResult;
        if (!info.limits.empty()) {
            constexpr int resourceWidth = 28;
            constexpr int limitWidth = 22;
            constexpr int separatorWidth = 79;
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
        } else {
            std::cout << "\nNo resource limits found.\n";
        }
    } else {
        std::cerr << "\nError reading resource limits: " << limitsResult.error().message() << "\n";
    }
}

void printCgroupInfo(const ProcessAnalyzer& analyzer, int targetPid) {
    auto cgroupResult = analyzer.getProcessCgroupInfo(targetPid);
    if (cgroupResult) {
        auto& info = *cgroupResult;
        if (!info.entries.empty()) {
            std::cout << "\nCgroup Membership:\n";
            for (const auto& entry : info.entries) {
                std::cout << "  " << entry.id << ":"
                          << escapeForTerminal(entry.controllers) << ":"
                          << escapeForTerminal(entry.path) << "\n";
            }
        } else {
            std::cout << "\nNo cgroup entries found.\n";
        }
    } else {
        std::cerr << "\nError reading cgroup info: " << cgroupResult.error().message() << "\n";
    }
}

void printAffinity(const ProcessAnalyzer& analyzer, int targetPid) {
    auto affinityResult = analyzer.getProcessCpuAffinity(targetPid);
    if (affinityResult) {
        const auto& cpus = affinityResult->cpus;
        if (!cpus.empty()) {
            std::cout << "\nCPU Affinity:\n  ";
            for (std::size_t i = 0; i < cpus.size(); ++i) {
                if (i != 0) { std::cout << ", "; }
                std::cout << cpus[i];
            }
            std::cout << "\n";
        } else {
            std::cout << "\nNo CPU affinity information found.\n";
        }
    } else {
        std::cerr << "\nError reading CPU affinity: " << affinityResult.error().message() << "\n";
    }
}

void printPerformance(const ProcessAnalyzer& analyzer, int targetPid, int perfDurationMs) {
    auto cpuResult = analyzer.getProcessCpuUsage(
        targetPid, std::chrono::milliseconds(perfDurationMs));
    auto ioResult = analyzer.getProcessDiskIoUsage(
        targetPid, std::chrono::milliseconds(perfDurationMs));
    std::cout << "\nPerformance (" << perfDurationMs << " ms sample):\n";
    if (cpuResult) {
        std::cout << "  CPU:         " << std::fixed << std::setprecision(1)
                  << cpuResult->cpuPercentage << "%\n";
    } else {
        std::cerr << "  CPU:         error: " << cpuResult.error().message() << "\n";
    }
    if (ioResult && !ioResult->ioAvailable) {
        std::cout << "  I/O:         N/A\n";
    } else if (ioResult) {
        std::cout << "  Read:        " << ioResult->readBytesPerSec << " bytes/s\n";
        std::cout << "  Write:       " << ioResult->writeBytesPerSec << " bytes/s\n";
    } else {
        std::cerr << "  I/O:         error: " << ioResult.error().message() << "\n";
    }
}

int runShow(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
    if (!args.pid.has_value()) {
        std::cerr << "Internal error: PID expected.\n";
        return 1;
    }
    int targetPid = *args.pid;

    auto infoResult = analyzer.getProcessDetails(targetPid);
    if (!infoResult) {
        std::cerr << "Error: " << infoResult.error().message() << "\n";
        return 1;
    }

    // If --columns is not used, print vertical details and exit.
    // --field routes through the shared output block below instead.
    if (args.selectedColumns.empty() && !args.outputFormat && !args.singleField) {
        bool ok = true;
        printVerticalProcessDetails(*infoResult);
        if (args.showChildren) {
            printChildren(analyzer, targetPid, args.noTruncateCmdline);
        }
        if (args.showDescendants) {
            printDescendants(analyzer, targetPid, args.noTruncateCmdline);
        }
        if (args.showOpenFiles) {
            ok = printOpenFiles(analyzer, targetPid) && ok;
        }
        if (args.showNetworkConnections) {
            ok = printNetworkConnections(analyzer, targetPid) && ok;
        }
        if (args.showThreads) {
            printThreads(analyzer, targetPid);
        }
        if (args.showEnv) {
            printEnvironment(analyzer, targetPid);
        }
        if (args.showMemoryMaps) {
            printMemoryMaps(analyzer, targetPid);
        }
        if (args.showLimits) {
            printResourceLimits(analyzer, targetPid);
        }
        if (args.showCgroupInfo) {
            printCgroupInfo(analyzer, targetPid);
        }
        if (args.showAffinity) {
            printAffinity(analyzer, targetPid);
        }
        if (args.showPerf) {
            printPerformance(analyzer, targetPid, args.perfDurationMs);
        }
        return ok ? 0 : 1; // Done with pid-specific output
    }
    // Otherwise, add to list for table/csv/json output
    std::vector<ProcessInfo> processesToDisplay;
    processesToDisplay.push_back(std::move(*infoResult));
    printProcesses(args, processesToDisplay);
    return 0;
}

int runUnknownCommand(const ParsedArguments& args) {
    std::cerr << "Error: Unknown command '" << args.command << "'.\n";
    printUsage();
    return 1;
}

int dispatchCommand(const ParsedArguments& args, const ProcessAnalyzer& analyzer) {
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
    return runUnknownCommand(args);
}

} // namespace

int runCommand(const ParsedArguments& args, ProcessAnalyzer& analyzer) {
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
        return 1;
    }
    return result;
}
