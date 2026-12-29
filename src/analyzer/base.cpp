// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/internal/filter_helpers.h"
#include <chrono>
#include <filesystem>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility> // For std::move
#include <vector>

namespace {

utils::Result<std::vector<ProcessInfo>> queryForParent(const ProcessAnalyzer& analyzer, int pid, const ProcessFilter& filter) {
    const auto& procPath = analyzer.getProcPath();
    const auto parent = Internal::checkDirectory(procPath / std::to_string(pid), utils::UtilsError::analyzerProcessNotFound);
    if (parent) return analyzer.queryProcesses(filter);
    if (parent.error() != utils::UtilsError::analyzerProcessNotFound) return std::unexpected(parent.error());

    // A missing parent has no children, but the proc directory itself may be missing.
    const auto check = Internal::checkDirectory(procPath);
    if (!check) return std::unexpected(check.error());
    return std::vector<ProcessInfo>{};
}

} // namespace

ProcessAnalyzer::ProcessAnalyzer(std::filesystem::path path) : procPath(std::move(path)) {}

const std::filesystem::path& ProcessAnalyzer::getProcPath() const {
    return procPath;
}

utils::Result<std::vector<int>> ProcessAnalyzer::getPids() const {
    auto entries = Internal::listNumericDirectories(procPath);
    if (!entries) return std::unexpected(entries.error());

    std::vector<int> pids;
    pids.reserve(entries->size());
    for (const auto& [pid, name] : *entries) {
        pids.push_back(pid);
    }
    return pids;
}

std::generator<int> ProcessAnalyzer::streamPidsFrom(ProcessAnalyzer analyzer) {
    auto pids = analyzer.getPids();
    if (!pids) co_return;
    for (int pid : *pids) {
        co_yield pid;
    }
}

std::generator<int> ProcessAnalyzer::streamPids() const {
    return streamPidsFrom(*this);
}

utils::Result<ProcessInfo> ProcessAnalyzer::getParentProcess(int pid) const {
    const auto check = Internal::checkDirectory(procPath);
    if (!check) return std::unexpected(check.error());

    auto processInfoResult = getProcessDetails(pid);
    if (!processInfoResult) {
        return std::unexpected(processInfoResult.error());
    }
    const pid_t ppid = processInfoResult->ppid;
    if (ppid == 0) { // No parent, or one outside this PID namespace
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    }
    return getProcessDetails(ppid);
}

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::getChildProcesses(int pid) const {
    ProcessFilter filter;
    filter.ppidFilter = pid;
    auto children = queryForParent(*this, pid, filter);
    if (children) std::erase_if(*children, [pid](const ProcessInfo& process) { return process.pid == pid; });
    return children;
}

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::getAllDescendantProcesses(int pid) const {
    auto snapshotResult = queryForParent(*this, pid, {});
    if (!snapshotResult || snapshotResult->empty()) return snapshotResult;

    // The snapshot is in PID order, so the children of each parent are too.
    std::vector<ProcessInfo> descendants;
    auto& processes = *snapshotResult;
    std::unordered_map<pid_t, std::vector<size_t>> childrenByParent;
    childrenByParent.reserve(processes.size());
    for (size_t i = 0; i < processes.size(); ++i) {
        childrenByParent[processes[i].ppid].push_back(i);
    }

    std::queue<pid_t> pending;
    std::unordered_set<pid_t> visited;
    visited.reserve(processes.size() + 1);
    // The root counts as visited, so a loop never lists it as its own descendant.
    visited.insert(pid);
    pending.push(pid);

    while (!pending.empty()) {
        const pid_t currentParent = pending.front();
        pending.pop();

        auto it = childrenByParent.find(currentParent);
        if (it == childrenByParent.end()) {
            continue;
        }
        for (size_t index : it->second) {
            const pid_t childPid = processes[index].pid;
            if (!visited.insert(childPid).second) {
                continue;
            }
            descendants.push_back(std::move(processes[index]));
            pending.push(childPid);
        }
    }
    return descendants;
}

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::snapshot() const {
    return queryProcesses();
}

std::generator<ProcessInfo> ProcessAnalyzer::streamProcessesFrom(ProcessAnalyzer analyzer) {
    auto pids = analyzer.getPids();
    if (!pids) co_return;
    auto context = analyzer.makeProcessRecordContext();
    for (int pid : *pids) {
        context.currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        auto detailsResult = analyzer.readProcessDetails(pid, context);
        if (detailsResult) {
            co_yield detailsResult.value();
        }
    }
}

std::generator<ProcessInfo> ProcessAnalyzer::streamProcesses() const {
    return streamProcessesFrom(*this);
}

std::generator<ProcessInfo> ProcessAnalyzer::streamQueryProcessesFrom(
    ProcessAnalyzer analyzer,
    ProcessFilter filter,
    ProcessSortField sortBy,
    SortOrder sortOrder
) {
    if (filter.customPredicate && !*filter.customPredicate) {
        throw std::invalid_argument("customPredicate is empty");
    }

    // Sorted queries require all results before ordering — fall back to queryProcesses.
    const bool needsSort =
        sortBy != ProcessSortField::pid || sortOrder != SortOrder::asc;
    // A PID lookup also uses queryProcesses to avoid enumerating all processes.
    if (filter.pidFilter || needsSort) {
        auto queryResult = analyzer.queryProcesses(filter, sortBy, sortOrder);
        if (queryResult) {
            for (const auto& pInfo : queryResult.value()) {
                co_yield pInfo;
            }
        }
        co_return;
    }

    // Filter-only path: stream lazily without buffering all processes.
    auto pids = analyzer.getPids();
    if (!pids) co_return;
    auto context = analyzer.makeProcessRecordContext();
    // The caller can take any time between two matches, so a later process can use a socket that is too new for old tables.
    constexpr std::chrono::milliseconds maxTableAge{100};
    Internal::SocketTableCache sockets{.procPath = analyzer.procPath, .maxTableAge = maxTableAge};
    for (int pid : *pids) {
        context.currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        auto detailsResult = analyzer.readProcessDetails(pid, context);
        if (detailsResult && Internal::passesFilters(filter, *detailsResult, sockets)) {
            co_yield *detailsResult;
        }
    }
}

std::generator<ProcessInfo> ProcessAnalyzer::streamQueryProcesses(
    ProcessFilter filter,
    ProcessSortField sortBy,
    SortOrder sortOrder
) const {
    return streamQueryProcessesFrom(*this, std::move(filter), sortBy, sortOrder);
}

