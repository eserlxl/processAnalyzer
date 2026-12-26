// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "utils/core.h"
#include "utils/types.h"

#include <sched.h>
#include <sys/resource.h>
#include <algorithm>
#include <limits>
#include <ranges>
#include <sstream>
#include <string>
#include <thread>

namespace {

// Adds the CPUs of a range-list token such as "0-3" or "2"; false when it is broken.
bool expandCpuToken(std::string_view token, std::vector<int>& out) {
    constexpr int cpuLimit = CPU_SETSIZE * 8; // the most CPUs that a kernel can be built for
    const auto dashPos = token.find('-');
    const auto first = utils::parseInteger<int>(token.substr(0, dashPos));
    const auto last = dashPos == std::string_view::npos ? first : utils::parseInteger<int>(token.substr(dashPos + 1));
    if (!first || !last || *first < 0 || *first > *last || *last >= cpuLimit) {
        return false;
    }
    for (int cpu = *first; cpu <= *last; ++cpu) {
        out.push_back(cpu);
    }
    return true;
}

struct ProcessSample {
    int pid;
    long long startTimeTicks;
    long long userTicks;
    long long kernelTicks;
    long long readBytes;
    long long writeBytes;
    bool ioAvailable;
    std::chrono::steady_clock::time_point statTime;
    std::chrono::steady_clock::time_point ioTime;
};

utils::Result<ProcessSample> readSample(const std::filesystem::path& procPath, int pid, ProcessUsageMode mode) {
    const auto directory = Internal::ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());

    std::chrono::steady_clock::time_point statTime;
    auto info = directory->readStat(&statTime);
    if (!info) {
        const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
        return std::unexpected(info.error() == std::errc::no_such_file_or_directory ? notFound : info.error());
    }
    std::chrono::steady_clock::time_point ioTime;
    if (mode != ProcessUsageMode::cpu) {
        if (const auto io = directory->readIo(*info); !io) return std::unexpected(io.error());
        ioTime = std::chrono::steady_clock::now();
    }
    return ProcessSample{
        .pid = pid,
        .startTimeTicks = info->startTimeTicks,
        .userTicks = info->cpuUserTimeTicks,
        .kernelTicks = info->cpuKernelTimeTicks,
        .readBytes = info->ioReadBytes,
        .writeBytes = info->ioWriteBytes,
        .ioAvailable = info->ioAvailable,
        .statTime = statTime,
        .ioTime = ioTime,
    };
}

utils::Result<double> cpuTicksPerSecond(const std::filesystem::path& procPath) {
    const auto ticks = ProcessAnalyzer::getSystemClockTicksPerSecond();
    if (!ticks) return std::unexpected(ticks.error());
    auto stat = utils::readTextFile(procPath / "stat");
    if (!stat) return std::unexpected(stat.error());

    std::istringstream lines(std::move(*stat));
    unsigned int cpus = 0;
    std::string line;
    while (std::getline(lines, line)) {
        const auto label = std::string_view(line).substr(0, line.find_first_of(" \t"));
        if (label.starts_with("cpu") && utils::parseInteger<unsigned int>(label.substr(3))) ++cpus;
    }
    return static_cast<double>(*ticks) * std::max(1U, cpus);
}

long long byteRate(long long before, long long after, std::chrono::steady_clock::duration elapsed) {
    const double rate = Internal::counterRate(before, after, elapsed);
    constexpr auto maxRate = std::numeric_limits<long long>::max();
    return rate >= static_cast<double>(maxRate) ? maxRate : static_cast<long long>(rate);
}

ProcessUsage usageBetween(const ProcessSample& before, const ProcessSample& after, double ticksPerSecond) {
    ProcessUsage usage{.pid = after.pid, .startTimeTicks = after.startTimeTicks};
    if (ticksPerSecond > 0.0) {
        const auto elapsed = after.statTime - before.statTime;
        const auto ticks = Internal::counterRate(before.userTicks, after.userTicks, elapsed)
                         + Internal::counterRate(before.kernelTicks, after.kernelTicks, elapsed);
        constexpr double percent = 100.0;
        usage.cpuPercentage = std::clamp(ticks / ticksPerSecond * percent, 0.0, percent);
    }
    usage.ioAvailable = before.ioAvailable && after.ioAvailable;
    if (usage.ioAvailable) {
        const auto elapsed = after.ioTime - before.ioTime;
        usage.readBytesPerSec = byteRate(before.readBytes, after.readBytes, elapsed);
        usage.writeBytesPerSec = byteRate(before.writeBytes, after.writeBytes, elapsed);
    }
    return usage;
}

utils::Result<std::vector<ProcessUsage>> sampleUsage(
    const std::filesystem::path& procPath, const std::vector<int>& pids,
    std::chrono::milliseconds duration, ProcessUsageMode mode, bool single) {
    // Without a free descriptor every process would look as if it had ended.
    const auto stopsSampling = [single](const std::error_code& error) {
        return single || Internal::isResourceExhaustion(error);
    };
    std::vector<ProcessSample> before;
    before.reserve(pids.size());
    for (const int pid : pids) {
        const auto sample = readSample(procPath, pid, mode);
        if (sample) before.push_back(*sample);
        else if (stopsSampling(sample.error())) return std::unexpected(sample.error());
    }
    std::vector<ProcessUsage> result;
    if (before.empty()) return result;

    const auto capacity = mode == ProcessUsageMode::diskIo ? utils::Result<double>{0.0} : cpuTicksPerSecond(procPath);
    if (!capacity) return std::unexpected(capacity.error());

    std::this_thread::sleep_for(duration);

    result.reserve(before.size());
    for (const auto& sample : before) {
        const auto after = readSample(procPath, sample.pid, mode);
        if (!after || after->startTimeTicks != sample.startTimeTicks) {
            const auto error = after ? utils::make_error_code(utils::UtilsError::analyzerProcessNotFound) : after.error();
            if (stopsSampling(error)) return std::unexpected(error);
            continue;
        }
        result.push_back(usageBetween(sample, *after, *capacity));
    }
    return result;
}

ProcessCpuUsage cpuUsage(const ProcessUsage& usage) {
    return {.pid = usage.pid, .cpuPercentage = usage.cpuPercentage};
}

ProcessDiskIoUsage diskIoUsage(const ProcessUsage& usage) {
    return {
        .pid = usage.pid,
        .readBytesPerSec = usage.readBytesPerSec,
        .writeBytesPerSec = usage.writeBytesPerSec,
        .ioAvailable = usage.ioAvailable,
    };
}

template <typename T>
utils::Result<std::vector<T>> allUsage(const ProcessAnalyzer& analyzer, std::chrono::milliseconds duration,
                                       ProcessUsageMode mode, T (*convert)(const ProcessUsage&)) {
    const auto pids = analyzer.getPids();
    if (!pids) return std::unexpected(pids.error());
    const auto usages = analyzer.getProcessUsage(*pids, duration, mode);
    if (!usages) return std::unexpected(usages.error());

    return *usages | std::views::transform(convert) | std::ranges::to<std::vector<T>>();
}

} // namespace

utils::Result<CpuSet> ProcessAnalyzer::getProcessCpuAffinity(int pid) const {
    auto content = Internal::readProcessFile(procPath, pid, "status");
    if (!content) return std::unexpected(content.error());

    std::istringstream iss{*content};
    std::string line;
    static constexpr std::string_view kPrefix = "Cpus_allowed_list:";
    while (std::getline(iss, line)) {
        if (!line.starts_with(kPrefix)) {
            continue;
        }
        const auto valueStr = utils::trim(line.substr(kPrefix.size()));
        CpuSet result;
        for (const auto& token : utils::split(valueStr, ',')) {
            if (!expandCpuToken(utils::trim(token), result.cpus)) {
                return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
            }
        }
        std::ranges::sort(result.cpus);
        const auto repeated = std::ranges::unique(result.cpus);
        result.cpus.erase(repeated.begin(), repeated.end());
        return result;
    }

    return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
}

utils::Result<void> ProcessAnalyzer::setProcessCpuAffinity(int pid, const CpuSet& affinity) const {
    const auto outsideMask = [](int cpu) { return cpu < 0 || cpu >= CPU_SETSIZE; };
    if (affinity.cpus.empty() || std::ranges::any_of(affinity.cpus, outsideMask)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
    }
    const auto check = Internal::checkControlTarget(procPath, pid);
    if (!check) return check;

    cpu_set_t mask;
    CPU_ZERO(&mask);
    for (int cpu : affinity.cpus) {
        CPU_SET(static_cast<size_t>(cpu), &mask);
    }
    return Internal::controlResult(::sched_setaffinity(pid, sizeof(mask), &mask));
}

utils::Result<void> ProcessAnalyzer::setProcessPriority(int pid, int niceValue) const {
    const auto check = Internal::checkControlTarget(procPath, pid);
    if (!check) return check;
    return Internal::controlResult(::setpriority(PRIO_PROCESS, static_cast<id_t>(pid), niceValue));
}

utils::Result<std::vector<ProcessUsage>> ProcessAnalyzer::getProcessUsage(
    const std::vector<int>& pids, std::chrono::milliseconds duration, ProcessUsageMode mode) const {
    return sampleUsage(procPath, pids, duration, mode, false);
}

utils::Result<ProcessCpuUsage> ProcessAnalyzer::getProcessCpuUsage(int pid, std::chrono::milliseconds duration) const {
    const auto usage = sampleUsage(procPath, {pid}, duration, ProcessUsageMode::cpu, true);
    if (!usage) return std::unexpected(usage.error());
    return cpuUsage(usage->front());
}

utils::Result<std::vector<ProcessCpuUsage>> ProcessAnalyzer::getAllProcessesCpuUsage(std::chrono::milliseconds duration) const {
    return allUsage(*this, duration, ProcessUsageMode::cpu, cpuUsage);
}

utils::Result<ProcessDiskIoUsage> ProcessAnalyzer::getProcessDiskIoUsage(int pid, std::chrono::milliseconds duration) const {
    const auto usage = sampleUsage(procPath, {pid}, duration, ProcessUsageMode::diskIo, true);
    if (!usage) return std::unexpected(usage.error());
    return diskIoUsage(usage->front());
}

utils::Result<std::vector<ProcessDiskIoUsage>> ProcessAnalyzer::getAllProcessesDiskIoUsage(std::chrono::milliseconds duration) const {
    return allUsage(*this, duration, ProcessUsageMode::diskIo, diskIoUsage);
}
