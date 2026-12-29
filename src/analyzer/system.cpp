
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "utils/types.h"
#include "utils/file.h"
#include "utils/string.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unistd.h>
#include <sys/statvfs.h>
#include <set>
#include <utility>

namespace process_analyzer {

using Internal::parseField;

// Anonymous namespace for helper functions
namespace {

struct RawCpuLine {
    int cpuId = -1;
    SystemCpuStats stats;
};

SystemCpuUsage computeCpuUsage(const SystemCpuStats& before, const SystemCpuStats& after) noexcept {
    const uint64_t stealDelta = Internal::counterDelta(before.steal, after.steal);
    const uint64_t ioWaitDelta = Internal::counterDelta(before.iowait, after.iowait);
    const uint64_t busyDelta = Internal::counterDelta(before.user, after.user)
                             + Internal::counterDelta(before.nice, after.nice)
                             + Internal::counterDelta(before.system, after.system)
                             + Internal::counterDelta(before.irq, after.irq)
                             + Internal::counterDelta(before.softirq, after.softirq)
                             + stealDelta;
    const uint64_t total = busyDelta + Internal::counterDelta(before.idle, after.idle) + ioWaitDelta;
    const auto percentage = [total](uint64_t ticks) {
        constexpr double percentScale = 100.0;
        return total == 0 ? 0.0 : static_cast<double>(ticks) / static_cast<double>(total) * percentScale;
    };
    return {
        .cpuPercentage = percentage(busyDelta),
        .ioWaitPercentage = percentage(ioWaitDelta),
        .stealPercentage = percentage(stealDelta),
    };
}

// Reads the times of a "cpu" or "cpuN" line. Old kernels do not have the two guest times.
bool parseCpuTimes(const std::vector<std::string_view>& fields, SystemCpuStats& stats) {
    constexpr std::array times{
        &SystemCpuStats::user, &SystemCpuStats::nice, &SystemCpuStats::system, &SystemCpuStats::idle,
        &SystemCpuStats::iowait, &SystemCpuStats::irq, &SystemCpuStats::softirq, &SystemCpuStats::steal,
        &SystemCpuStats::guest, &SystemCpuStats::guestNice,
    };
    constexpr std::size_t guestTimes = 2;
    if (fields.size() <= times.size() - guestTimes) return false;
    for (std::size_t i = 0; i < std::min(times.size(), fields.size() - 1); ++i) {
        if (!parseField(fields[i + 1], stats.*times[i])) return false;
    }
    return true;
}

// Parse all per-CPU lines (cpu0, cpu1, ...) from /proc/stat content.
// The aggregate "cpu" line and lines with a broken label or time are skipped.
std::vector<RawCpuLine> parsePerCpuLines(const std::string& content) {
    std::vector<RawCpuLine> result;
    std::istringstream iss{content};
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.starts_with("cpu")) continue;
        const auto fields = Internal::splitFields(line);
        RawCpuLine raw;
        if (parseField(fields[0].substr(3), raw.cpuId) && raw.cpuId >= 0 && parseCpuTimes(fields, raw.stats)) {
            result.push_back(raw);
        }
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
        if (!line.starts_with("btime ")) continue; // The lines before it can hold thousands of counters.
        const auto fields = Internal::splitFields(line);
        long long bootTimeUnix = 0;
        if (fields.size() != 2 || !parseField(fields[1], bootTimeUnix) || bootTimeUnix < 0) break;
        return bootTimeUnix;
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
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    return ticks;
}

Internal::ProcessRecordContext ProcessAnalyzer::makeProcessRecordContext() const {
    return Internal::makeProcessRecordContext(*this);
}

Internal::ProcessRecordContext Internal::makeProcessRecordContext(const ProcessAnalyzer& analyzer) {
    const auto bootTime = analyzer.getSystemBootTimeUnix();
    const auto clockTicks = ProcessAnalyzer::getSystemClockTicksPerSecond();
    const auto now = std::chrono::system_clock::now();
    return {
        .bootTimeUnix = bootTime ? std::optional{*bootTime} : std::nullopt,
        .clockTicksPerSecond = clockTicks.value_or(0),
        .currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(now.time_since_epoch()).count(),
        .userNames = {},
        .failedLookups = {},
    };
}

// Implementation of ProcessAnalyzer::getSystemMemoryInfo
utils::Result<SystemMemoryInfo> ProcessAnalyzer::getSystemMemoryInfo() const {
    auto content = utils::readTextFile((procPath / "meminfo").string());
    if (!content) {
        return std::unexpected(content.error());
    }

    SystemMemoryInfo info;
    const auto targets = std::to_array<std::pair<std::string_view, unsigned long*>>({
        {"MemTotal:", &info.totalKB},
        {"MemFree:", &info.freeKB},
        {"MemAvailable:", &info.availableKB},
        {"Buffers:", &info.buffersKB},
        {"Cached:", &info.cachedKB}, // not "SwapCached:"
        {"SwapTotal:", &info.swapTotalKB},
        {"SwapFree:", &info.swapFreeKB},
    });

    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        for (const auto& [label, value] : targets) {
            if (!line.starts_with(label)) continue;
            // Each line is "<Label>: <value> kB".
            const auto fields = Internal::splitFields(line);
            if (fields.size() != 3 || fields[2] != "kB" || !parseField(fields[1], *value)) {
                return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
            }
        }
    }
    if (info.totalKB == 0) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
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
    const auto fields = Internal::splitFields(*content);
    if (fields.size() < 3 || !parseField(fields[0], avg.oneMin)
        || !parseField(fields[1], avg.fiveMin) || !parseField(fields[2], avg.fifteenMin)) {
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
        const auto fields = Internal::splitFields(line);
        if (fields.size() < 2) continue;
        bool valid = true;
        if (fields[0] == "intr") {
            valid = parseField(fields[1], stats.interruptsTotal);
            for (const auto count : fields | std::views::drop(2)) {
                valid = parseField(count, stats.interruptsByNumber.emplace_back()) && valid;
            }
        } else if (fields[0] == "ctxt") {
            valid = parseField(fields[1], stats.contextSwitches);
        } else if (fields[0] == "processes") {
            valid = parseField(fields[1], stats.processesForked);
        }
        if (!valid) {
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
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
        if (!parseCpuTimes(Internal::splitFields(line), stats)) {
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
        }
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

    return computeCpuUsage(*stats1, *stats2);
}

// Implementation of ProcessAnalyzer::getSystemDiskIoStats
utils::Result<std::vector<DiskIoDeviceStats>> ProcessAnalyzer::getSystemDiskIoStats() const {
    auto content = utils::readTextFile((procPath / "diskstats").string());
    if (!content) {
        return std::unexpected(content.error());
    }
    std::vector<DiskIoDeviceStats> result;
    for (const auto line : *content | std::views::split('\n')) {
        const auto fields = Internal::splitFields(std::string_view(line));
        if (fields.empty()) continue;
        auto& dev = result.emplace_back();
        const std::array counters{
            &dev.readsCompleted, &dev.readsMerged, &dev.sectorsRead, &dev.readTimeMs,
            &dev.writesCompleted, &dev.writesMerged, &dev.sectorsWritten, &dev.writeTimeMs,
            &dev.ioInProgress, &dev.ioProgressMs, &dev.ioWeightedTimeMs,
        };
        if (fields.size() < 3 || !utils::parseInteger<unsigned int>(fields[0]) ||
            !utils::parseInteger<unsigned int>(fields[1]) ||
            !Internal::parseCounters(std::span(fields).subspan(3), counters)) {
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
        }
        dev.deviceName = fields[2];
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
        MountPointInfo mp{};
        // The source can be empty, and only a literal space separates fields.
        if (!std::getline(ls, mp.mountSource, ' ') || !std::getline(ls, mp.mountPoint, ' ') ||
            !std::getline(ls, mp.filesystemType, ' ') || ls.eof()) continue;
        mp.mountSource = decodeMountEscapes(mp.mountSource);
        mp.mountPoint = decodeMountEscapes(mp.mountPoint);
        mp.filesystemType = decodeMountEscapes(mp.filesystemType);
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

    // Parse uptime: the first field is seconds, and they must fit into the integer below.
    constexpr double uptimeLimit = 0x1p63;
    const auto uptimeFields = Internal::splitFields(*uptimeContent);
    double uptimeSecs = 0.0;
    if (uptimeFields.empty() || !parseField(uptimeFields[0], uptimeSecs) || uptimeSecs < 0 || uptimeSecs >= uptimeLimit) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }
    info.uptime = std::chrono::seconds(static_cast<long long>(uptimeSecs));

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

    // Another proc tree can bring its own os-release; the real one has none.
    auto osReleaseContent = utils::readTextFile((procPath / "etc" / "os-release").string());
    if (!osReleaseContent) {
        osReleaseContent = utils::readTextFile("/etc/os-release");
    }
    if (osReleaseContent) {
        std::istringstream ls(*osReleaseContent);
        std::string oLine;
        while (std::getline(ls, oLine)) {
            constexpr std::size_t namePrefixLen = 5; // "NAME="
            if (oLine.starts_with("NAME=")) {
                info.osName = oLine.substr(namePrefixLen);
                const char quote = info.osName.empty() ? '\0' : info.osName.front();
                if ((quote == '"' || quote == '\'') && info.osName.size() > 1 && info.osName.back() == quote) {
                    info.osName = info.osName.substr(1, info.osName.size() - 2);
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
            .cpuPercentage = computeCpuUsage(it->second->stats, s2.stats).cpuPercentage,
        });
    }
    return result;
}

} // namespace process_analyzer
