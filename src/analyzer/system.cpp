
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "utils/types.h"
#include "utils/file.h"
#include "utils/string.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unistd.h>
#include <sys/statvfs.h>
#include <cctype>
#include <set>

// Anonymous namespace for helper functions
namespace {

struct RawCpuLine {
    int cpuId = -1;
    SystemCpuStats stats;
};

double computeCpuPercentage(const SystemCpuStats& before, const SystemCpuStats& after) noexcept {
    const uint64_t busyDelta = Internal::counterDelta(before.user, after.user)
                             + Internal::counterDelta(before.nice, after.nice)
                             + Internal::counterDelta(before.system, after.system)
                             + Internal::counterDelta(before.irq, after.irq)
                             + Internal::counterDelta(before.softirq, after.softirq)
                             + Internal::counterDelta(before.steal, after.steal);
    const uint64_t idleDelta = Internal::counterDelta(before.idle, after.idle)
                             + Internal::counterDelta(before.iowait, after.iowait);
    if (busyDelta + idleDelta == 0) {
        return 0.0;
    }
    constexpr double percentScale = 100.0;
    return static_cast<double>(busyDelta) / static_cast<double>(busyDelta + idleDelta) * percentScale;
}

// Parse all per-CPU lines (cpu0, cpu1, ...) from /proc/stat content.
// Lines starting with "cpu " (aggregate) or non-digit suffix are skipped.
std::vector<RawCpuLine> parsePerCpuLines(const std::string& content) {
    std::vector<RawCpuLine> result;
    std::istringstream iss{content};
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.starts_with("cpu") || line.size() < 4) continue;
        if (!std::isdigit(static_cast<unsigned char>(line[3]))) continue;
        std::istringstream ls(line);
        std::string label;
        RawCpuLine raw;
        if (!(ls >> label >> raw.stats.user >> raw.stats.nice >> raw.stats.system >> raw.stats.idle
                        >> raw.stats.iowait >> raw.stats.irq >> raw.stats.softirq >> raw.stats.steal)) {
            continue;
        }
        raw.cpuId = std::stoi(label.substr(3));
        result.push_back(raw);
    }
    return result;
}

// Decode octal escape sequences (\NNN) used by the kernel in /proc/mounts fields.
std::string decodeMountEscapes(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    auto isOctal = [](char ch) { return ch >= '0' && ch <= '7'; };
    for (std::size_t i = 0; i < input.size(); ++i) {
        if (input[i] == '\\' && i + 3 < input.size()
            && isOctal(input[i + 1]) && isOctal(input[i + 2]) && isOctal(input[i + 3])) {
            const int value = ((input[i + 1] - '0') * 64)
                            + ((input[i + 2] - '0') * 8)
                            + (input[i + 3] - '0');
            constexpr int maxByteValue = 0xFF;
            if (value <= maxByteValue) {
                out.push_back(static_cast<char>(static_cast<unsigned char>(value)));
                i += 3;
                continue;
            }
        }
        out.push_back(input[i]);
    }
    return out;
}

// Helper to parse /proc/stat for system boot time
utils::Result<long long> parseSystemBootTime(std::string_view statContent) {
    std::istringstream iss{std::string(statContent)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.starts_with("btime ")) {
            std::istringstream lineStream(line);
            std::string label; // "btime"
            long long bootTimeUnix;
            if (!(lineStream >> label >> bootTimeUnix)) {
                return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
            }
            return bootTimeUnix;
        }
    }
    return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
}

} // anonymous namespace

// Implementation of ProcessAnalyzer::getSystemBootTimeUnix
utils::Result<long long> ProcessAnalyzer::getSystemBootTimeUnix() const {
    auto statContent = utils::readTextFile((procPath / "stat").string());
    if (!statContent) {
        return std::unexpected(statContent.error());
    }
    return parseSystemBootTime(*statContent);
}

// Implementation of ProcessAnalyzer::getSystemClockTicksPerSecond
utils::Result<long> ProcessAnalyzer::getSystemClockTicksPerSecond() {
    long ticks = sysconf(_SC_CLK_TCK);
    if (ticks == -1) {
        return std::unexpected(std::error_code(errno, std::system_category()));
    }
    return ticks;
}

Internal::ProcessRecordContext ProcessAnalyzer::makeProcessRecordContext() const {
    const auto bootTime = getSystemBootTimeUnix();
    const auto clockTicks = getSystemClockTicksPerSecond();
    const auto now = std::chrono::system_clock::now();
    return {
        .bootTimeUnix = bootTime ? std::optional{*bootTime} : std::nullopt,
        .clockTicksPerSecond = clockTicks.value_or(0),
        .currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count(),
        .userNames = {},
    };
}

// Implementation of ProcessAnalyzer::getSystemMemoryInfo
utils::Result<SystemMemoryInfo> ProcessAnalyzer::getSystemMemoryInfo() const {
    auto content = utils::readTextFile((procPath / "meminfo").string());
    if (!content) {
        return std::unexpected(content.error());
    }

    SystemMemoryInfo info;
    // Each /proc/meminfo line is "<Label>: <value> kB"; pull out the value.
    auto readKb = [](const std::string& line, unsigned long& out) {
        std::istringstream ls(line);
        std::string label;
        unsigned long value = 0;
        std::string unit;
        if (ls >> label >> value >> unit) {
            out = value;
        }
    };

    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.starts_with("MemTotal:")) {
            readKb(line, info.memTotal);
        } else if (line.starts_with("MemFree:")) {
            readKb(line, info.memFree);
        } else if (line.starts_with("MemAvailable:")) {
            readKb(line, info.memAvailable);
        } else if (line.starts_with("Buffers:")) {
            readKb(line, info.buffers);
        } else if (line.starts_with("Cached:")) { // not "SwapCached:"
            readKb(line, info.cached);
        } else if (line.starts_with("SwapTotal:")) {
            readKb(line, info.swapTotal);
        } else if (line.starts_with("SwapFree:")) {
            readKb(line, info.swapFree);
        }
    }
    return info;
}

// Implementation of ProcessAnalyzer::getSystemLoadAverage
utils::Result<SystemLoadAverage> ProcessAnalyzer::getSystemLoadAverage() const {
    auto content = utils::readTextFile((procPath / "loadavg").string());
    if (!content) {
        return std::unexpected(content.error());
    }
    SystemLoadAverage avg;
    std::istringstream iss{*content};
    if (!(iss >> avg.oneMin >> avg.fiveMin >> avg.fifteenMin)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }
    return avg;
}

// Implementation of ProcessAnalyzer::getSystemActivityStats
utils::Result<SystemActivityStats> ProcessAnalyzer::getSystemActivityStats() const {
    auto content = utils::readTextFile((procPath / "stat").string());
    if (!content) {
        return std::unexpected(content.error());
    }
    SystemActivityStats stats{};
    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.starts_with("intr ")) {
            std::istringstream ls(line);
            std::string label;
            ls >> label >> stats.interruptsTotal;
            uint64_t count = 0;
            while (ls >> count) {
                stats.interruptsByNumber.push_back(count);
            }
        } else if (line.starts_with("ctxt ")) {
            std::istringstream ls(line);
            std::string label;
            ls >> label >> stats.contextSwitches;
        } else if (line.starts_with("processes ")) {
            std::istringstream ls(line);
            std::string label;
            ls >> label >> stats.processesForked;
        }
    }
    return stats;
}

// Implementation of ProcessAnalyzer::getSystemActivityRates
utils::Result<SystemActivityRates> ProcessAnalyzer::getSystemActivityRates(
    std::chrono::milliseconds duration) const {
    auto snap1 = getSystemActivityStats();
    if (!snap1) return std::unexpected(snap1.error());
    const auto t1 = std::chrono::steady_clock::now();

    std::this_thread::sleep_for(duration);

    auto snap2 = getSystemActivityStats();
    if (!snap2) return std::unexpected(snap2.error());
    const auto t2 = std::chrono::steady_clock::now();

    const auto elapsed = t2 - t1;
    return SystemActivityRates{
        .contextSwitchesPerSec = Internal::counterRate(snap1->contextSwitches, snap2->contextSwitches, elapsed),
        .interruptsPerSec      = Internal::counterRate(snap1->interruptsTotal, snap2->interruptsTotal, elapsed),
        .processForkRate       = Internal::counterRate(snap1->processesForked, snap2->processesForked, elapsed),
    };
}

// Implementation of ProcessAnalyzer::getSystemCpuStats
utils::Result<SystemCpuStats> ProcessAnalyzer::getSystemCpuStats() const {
    auto content = utils::readTextFile((procPath / "stat").string());
    if (!content) {
        return std::unexpected(content.error());
    }

    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.starts_with("cpu ")) {
            continue;
        }
        SystemCpuStats stats;
        std::string label;
        std::istringstream ls(line);
        if (!(ls >> label >> stats.user >> stats.nice >> stats.system >> stats.idle
                          >> stats.iowait >> stats.irq >> stats.softirq >> stats.steal)) {
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
        }
        ls >> stats.guest >> stats.guestNice; // optional fields; ignore failures
        return stats;
    }

    return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
}

// Implementation of ProcessAnalyzer::getSystemCpuUsage
utils::Result<SystemCpuUsage> ProcessAnalyzer::getSystemCpuUsage(std::chrono::milliseconds duration) const {
    auto stats1 = getSystemCpuStats();
    if (!stats1) {
        return std::unexpected(stats1.error());
    }

    std::this_thread::sleep_for(duration);

    auto stats2 = getSystemCpuStats();
    if (!stats2) {
        return std::unexpected(stats2.error());
    }

    return SystemCpuUsage{computeCpuPercentage(*stats1, *stats2)};
}

// Implementation of ProcessAnalyzer::getSystemDiskIoStats
utils::Result<std::vector<DiskIoDeviceStats>> ProcessAnalyzer::getSystemDiskIoStats() const {
    auto content = utils::readTextFile((procPath / "diskstats").string());
    if (!content) {
        return std::unexpected(content.error());
    }
    std::vector<DiskIoDeviceStats> result;
    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        int major = 0;
        int minor = 0;
        DiskIoDeviceStats dev{};
        if (!(ls >> major >> minor >> dev.deviceName
                 >> dev.readsCompleted >> dev.readsMerged >> dev.sectorsRead >> dev.readTimeMs
                 >> dev.writesCompleted >> dev.writesMerged >> dev.sectorsWritten >> dev.writeTimeMs
                 >> dev.ioInProgress >> dev.ioProgressMs >> dev.ioWeightedTimeMs)) {
            continue;
        }
        result.push_back(std::move(dev));
    }
    return result;
}

// Implementation of ProcessAnalyzer::getSystemDiskIoRates
utils::Result<std::vector<DiskIoDeviceRates>> ProcessAnalyzer::getSystemDiskIoRates(
    std::chrono::milliseconds duration) const {
    auto snap1 = getSystemDiskIoStats();
    if (!snap1) return std::unexpected(snap1.error());
    const auto t1 = std::chrono::steady_clock::now();

    std::this_thread::sleep_for(duration);

    auto snap2 = getSystemDiskIoStats();
    if (!snap2) return std::unexpected(snap2.error());
    const auto t2 = std::chrono::steady_clock::now();

    const auto elapsed = t2 - t1;

    std::unordered_map<std::string, const DiskIoDeviceStats*> map1;
    map1.reserve(snap1->size());
    for (const auto& s : *snap1) {
        map1.emplace(s.deviceName, &s);
    }

    std::vector<DiskIoDeviceRates> rates;
    rates.reserve(snap2->size());
    for (const auto& s2 : *snap2) {
        auto it = map1.find(s2.deviceName);
        if (it == map1.end()) continue;
        const auto& s1 = *it->second;
        DiskIoDeviceRates r;
        r.deviceName           = s2.deviceName;
        r.readsPerSec          = Internal::counterRate(s1.readsCompleted, s2.readsCompleted, elapsed);
        r.writesPerSec         = Internal::counterRate(s1.writesCompleted, s2.writesCompleted, elapsed);
        r.sectorsReadPerSec    = Internal::counterRate(s1.sectorsRead, s2.sectorsRead, elapsed);
        r.sectorsWrittenPerSec = Internal::counterRate(s1.sectorsWritten, s2.sectorsWritten, elapsed);
        rates.push_back(std::move(r));
    }
    return rates;
}

// Implementation of ProcessAnalyzer::getSystemDiskUsage
utils::Result<std::vector<MountPointInfo>> ProcessAnalyzer::getSystemDiskUsage() const {
    auto content = utils::readTextFile((procPath / "mounts").string());
    if (!content) {
        return std::unexpected(content.error());
    }
    static const std::set<std::string> pseudoFsTypes{
        "proc", "sysfs", "devtmpfs", "cgroup", "cgroup2", "tmpfs", "devpts",
        "hugetlbfs", "mqueue", "debugfs", "tracefs", "securityfs", "pstore",
        "bpf", "autofs", "fusectl", "efivarfs", "configfs",
        // kernel virtual filesystems and read-only squashfs images
        "binfmt_misc", "squashfs", "ramfs",
    };
    std::vector<MountPointInfo> entries;
    std::unordered_map<std::string, std::size_t> indexByMountPoint;
    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        std::istringstream ls(line);
        MountPointInfo mp;
        std::string opts;
        std::string freq;
        std::string passno;
        if (!(ls >> mp.device >> mp.mountPoint >> mp.filesystemType >> opts >> freq >> passno)) {
            continue;
        }
        mp.device = decodeMountEscapes(mp.device);
        mp.mountPoint = decodeMountEscapes(mp.mountPoint);
        // A later mount at the same path hides earlier ones, even if its type is filtered out.
        auto [it, inserted] = indexByMountPoint.try_emplace(mp.mountPoint, entries.size());
        if (inserted) {
            entries.push_back(std::move(mp));
        } else {
            entries[it->second] = std::move(mp);
        }
    }
    std::vector<MountPointInfo> result;
    for (auto& mp : entries) {
        if (pseudoFsTypes.contains(mp.filesystemType)) continue;
        struct statvfs sv{};
        if (statvfs(mp.mountPoint.c_str(), &sv) != 0) continue;
        mp.totalSpaceBytes = static_cast<unsigned long long>(sv.f_blocks) * sv.f_frsize;
        if (mp.totalSpaceBytes == 0) continue;
        mp.freeSpaceBytes = static_cast<unsigned long long>(sv.f_bfree) * sv.f_frsize;
        mp.availableSpaceBytes = static_cast<unsigned long long>(sv.f_bavail) * sv.f_frsize;
        result.push_back(std::move(mp));
    }
    return result;
}

// Implementation of ProcessAnalyzer::getSystemInfo
utils::Result<SystemInfo> ProcessAnalyzer::getSystemInfo() const {
    auto uptimeContent = utils::readTextFile((procPath / "uptime").string());
    if (!uptimeContent) {
        return std::unexpected(uptimeContent.error());
    }
    auto versionContent = utils::readTextFile((procPath / "version").string());
    if (!versionContent) {
        return std::unexpected(versionContent.error());
    }

    SystemInfo info;

    // Parse uptime: first double is seconds
    {
        std::istringstream ls(*uptimeContent);
        double uptimeSecs = 0.0;
        if (ls >> uptimeSecs) {
            info.uptime = std::chrono::seconds(static_cast<long long>(uptimeSecs));
        }
    }

    // Kernel version: entire first line of /proc/version
    {
        std::istringstream ls(*versionContent);
        std::getline(ls, info.kernelVersion);
        info.kernelVersion = utils::trim(info.kernelVersion);
    }

    // Hostname: /proc/sys/kernel/hostname
    auto hostnameContent = utils::readTextFile((procPath / "sys" / "kernel" / "hostname").string());
    if (hostnameContent) {
        info.hostname = utils::trim(*hostnameContent);
    }

    // Try the canonical path first; fall back to procPath/etc/os-release for test mocks.
    auto osReleaseContent = utils::readTextFile("/etc/os-release");
    if (!osReleaseContent) {
        osReleaseContent = utils::readTextFile((procPath / "etc" / "os-release").string());
    }
    if (osReleaseContent) {
        std::istringstream ls(*osReleaseContent);
        std::string oLine;
        while (std::getline(ls, oLine)) {
            constexpr std::size_t namePrefixLen = 5; // "NAME="
            if (oLine.starts_with("NAME=")) {
                info.osName = oLine.substr(namePrefixLen);
                // Strip surrounding quotes
                if (!info.osName.empty() && info.osName.front() == '"') {
                    info.osName = info.osName.substr(1);
                }
                if (!info.osName.empty() && info.osName.back() == '"') {
                    info.osName.pop_back();
                }
                break;
            }
        }
    }
    if (info.osName.empty()) {
        info.osName = "Linux";
    }

    return info;
}

// Implementation of ProcessAnalyzer::getPerCpuUsage
utils::Result<PerCpuUsage> ProcessAnalyzer::getPerCpuUsage(std::chrono::milliseconds duration) const {
    auto content1 = utils::readTextFile((procPath / "stat").string());
    if (!content1) {
        return std::unexpected(content1.error());
    }

    std::this_thread::sleep_for(duration);

    auto content2 = utils::readTextFile((procPath / "stat").string());
    if (!content2) {
        return std::unexpected(content2.error());
    }

    const auto snap1 = parsePerCpuLines(*content1);
    const auto snap2 = parsePerCpuLines(*content2);

    std::unordered_map<int, const RawCpuLine*> map1;
    map1.reserve(snap1.size());
    for (const auto& s : snap1) {
        map1.emplace(s.cpuId, &s);
    }

    PerCpuUsage result;
    result.cpuUsages.reserve(snap2.size());
    for (const auto& s2 : snap2) {
        auto it = map1.find(s2.cpuId);
        if (it == map1.end()) continue;
        result.cpuUsages.push_back(SingleCpuUsage{
            .cpuId = s2.cpuId,
            .cpuPercentage = computeCpuPercentage(it->second->stats, s2.stats),
        });
    }
    return result;
}
