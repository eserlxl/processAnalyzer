// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <algorithm>
#include <utility>
#include <vector>

#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "analyzer/internal/filter_helpers.h"
#include "analyzer/internal/helpers.h"
#include "utils/types.h"

namespace process_analyzer {

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::queryProcesses(
    const ProcessFilter& filter,
    ProcessSortField sortBy,
    SortOrder sortOrder
) const {
    Internal::ProcessRecordContext context{};
    return Internal::queryProcesses(*this, filter, context, sortBy, sortOrder);
}

utils::Result<std::vector<ProcessInfo>> Internal::queryProcesses(
    const ProcessAnalyzer& analyzer, const ProcessFilter& filter, ProcessRecordContext& context,
    ProcessSortField sortBy, SortOrder sortOrder) {
    if (filter.customPredicate && !*filter.customPredicate) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
    }

    const auto& procPath = analyzer.getProcPath();
    std::vector<int> pids;
    if (filter.pidFilter) {
        // A direct PID lookup bypasses the directory listing in getPids().
        const auto check = Internal::checkDirectory(procPath);
        if (!check) return std::unexpected(check.error());
        if (*filter.pidFilter <= 0) return std::vector<ProcessInfo>{};
        pids.push_back(*filter.pidFilter);
    } else {
        auto result = analyzer.getPids();
        if (!result) return std::unexpected(result.error());
        pids = std::move(*result);
    }

    context = makeProcessRecordContext(analyzer);
    Internal::SocketTableCache sockets{.procPath = procPath};

    std::vector<ProcessInfo> filteredProcesses;

    for (int pid : pids) {
        auto detailsResult = readProcessDetails(procPath, pid, context);
        if (!detailsResult) {
            if (Internal::isResourceExhaustion(detailsResult.error())) return std::unexpected(detailsResult.error());
            continue;
        }
        const auto match = Internal::passesFilters(filter, *detailsResult, sockets);
        if (!match && isResourceExhaustion(match.error())) return std::unexpected(match.error());
        if (match.value_or(false)) {
            filteredProcesses.push_back(std::move(*detailsResult));
        }
    }

    // Filtering preserves the ascending PID order from getPids(), which also breaks ties for other fields.
    if (sortBy == ProcessSortField::pid) {
        if (sortOrder == SortOrder::desc) std::ranges::reverse(filteredProcesses);
        return filteredProcesses;
    }

    // compareLess implements the strict ordering for the selected field. For
    // descending order we swap the operands rather than negating the result:
    // negating would make comp(a,b) and comp(b,a) both true for equal keys,
    // violating the strict-weak-ordering precondition of std::ranges::stable_sort.
    auto compareLess = [&](const ProcessInfo& a, const ProcessInfo& b) {
        switch (sortBy) {
            case ProcessSortField::pid:             return a.pid < b.pid;
            case ProcessSortField::ppid:            return a.ppid < b.ppid;
            case ProcessSortField::rss:             return a.residentMemoryKB < b.residentMemoryKB;
            case ProcessSortField::vmsize:          return a.virtualMemoryKB < b.virtualMemoryKB;
            case ProcessSortField::startTime:       return a.startTimeTicks < b.startTimeTicks;
            case ProcessSortField::cpuTime:
                return static_cast<unsigned long long>(a.cpuUserTimeTicks) + a.cpuKernelTimeTicks
                     < static_cast<unsigned long long>(b.cpuUserTimeTicks) + b.cpuKernelTimeTicks;
            case ProcessSortField::name:            return a.name < b.name;
            case ProcessSortField::executablePath:  return a.executablePath < b.executablePath;
            case ProcessSortField::cmdline:         return a.cmdline < b.cmdline;
            case ProcessSortField::uid:             return a.uid < b.uid;
            case ProcessSortField::user:            return a.username < b.username;
            case ProcessSortField::state:           return a.state < b.state;
            case ProcessSortField::threads:         return a.threadCount < b.threadCount;
            case ProcessSortField::cwd:             return a.currentWorkingDirectory < b.currentWorkingDirectory;
            case ProcessSortField::cpuUserTime:     return a.cpuUserTimeTicks < b.cpuUserTimeTicks;
            case ProcessSortField::cpuKernelTime:   return a.cpuKernelTimeTicks < b.cpuKernelTimeTicks;
            case ProcessSortField::ioReadBytes:     return a.ioReadBytes < b.ioReadBytes;
            case ProcessSortField::ioWriteBytes:    return a.ioWriteBytes < b.ioWriteBytes;
            case ProcessSortField::priority:        return a.priority < b.priority;
            case ProcessSortField::swap:            return a.swapKB < b.swapKB;
        }
        std::unreachable();
    };
    std::ranges::stable_sort(filteredProcesses,
        [&](const ProcessInfo& a, const ProcessInfo& b) {
            return (sortOrder == SortOrder::asc) ? compareLess(a, b) : compareLess(b, a);
        }
    );
    if (sortBy == ProcessSortField::ioReadBytes || sortBy == ProcessSortField::ioWriteBytes) {
        std::ranges::stable_partition(filteredProcesses, &ProcessInfo::ioAvailable);
    } else if (sortBy == ProcessSortField::uid || sortBy == ProcessSortField::user) {
        std::ranges::stable_partition(filteredProcesses, &ProcessInfo::uidKnown);
    } else if (sortBy == ProcessSortField::swap) {
        std::ranges::stable_partition(filteredProcesses, &ProcessInfo::swapKnown);
    }

    return filteredProcesses;
}

} // namespace process_analyzer
