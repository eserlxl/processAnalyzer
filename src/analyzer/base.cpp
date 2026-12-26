// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/internal/filter_helpers.h"
#include <filesystem>
#include <queue>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility> // For std::move
#include <vector>

ProcessAnalyzer::ProcessAnalyzer(std::filesystem::path procPath) : procPath(std::move(procPath)) {}

void ProcessAnalyzer::setProcPath(const std::filesystem::path& newPath) {
    procPath = newPath;
}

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

std::generator<int> ProcessAnalyzer::streamPids() const {
    auto pids = getPids();
    if (!pids) co_return;
    for (int pid : *pids) {
        co_yield pid;
    }
}

utils::Result<ProcessInfo> ProcessAnalyzer::getParentProcess(int pid) const {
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
    std::vector<ProcessInfo> children;

    // Check if the parent PID exists and we have permissions to access it
    auto checkParent = Internal::checkPidPathExistsAndPermissions(procPath, pid);
    if (!checkParent) {
        if (checkParent.error() == utils::make_error_code(utils::UtilsError::analyzerProcessNotFound)) {
            // If the parent process doesn't exist, it can't have children.
            // Return an empty list, not an error.
            return children;
        }
        return std::unexpected(checkParent.error());
    }

    auto snapshotResult = snapshot();
    if (!snapshotResult) {
        return std::unexpected(snapshotResult.error());
    }

    for (auto& process : *snapshotResult) {
        if (process.pid != pid && process.ppid == pid) {
            children.push_back(std::move(process));
        }
    }
    return children;
}

// Implement getAllDescendantProcesses
utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::getAllDescendantProcesses(int pid) const {
    std::vector<ProcessInfo> descendants;

    // As in getChildProcesses(), an absent root has no descendants.
    auto checkParent = Internal::checkPidPathExistsAndPermissions(procPath, pid);
    if (!checkParent) {
        if (checkParent.error() == utils::make_error_code(utils::UtilsError::analyzerProcessNotFound)) {
            return descendants;
        }
        return std::unexpected(checkParent.error());
    }

    auto snapshotResult = snapshot();
    if (!snapshotResult) {
        return std::unexpected(snapshotResult.error());
    }

    // The snapshot is in PID order, so the children of each parent are too.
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

// Implementation of snapshot
utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::snapshot() const {
    std::vector<ProcessInfo> processList;
    auto pidsResult = getPids();
    if (!pidsResult) {
        return std::unexpected(pidsResult.error());
    }
    auto context = makeProcessRecordContext();

    for (int pid : pidsResult.value()) {
        auto detailsResult = readProcessDetails(pid, context);
        if (detailsResult) {
            processList.push_back(detailsResult.value());
        }
        // If we can't get details for a process, skip it.
    }
    return processList;
}

std::generator<ProcessInfo> ProcessAnalyzer::streamProcesses() const {
    auto pids = getPids();
    if (!pids) co_return;
    auto context = makeProcessRecordContext();
    for (int pid : *pids) {
        auto detailsResult = readProcessDetails(pid, context);
        if (detailsResult) {
            co_yield detailsResult.value();
        }
    }
}

// Implement streamQueryProcesses
std::generator<ProcessInfo> ProcessAnalyzer::streamQueryProcesses(
    ProcessFilter filter,
    ProcessSortField sortBy,
    SortOrder sortOrder
) const {
    if (filter.customPredicate && !*filter.customPredicate) {
        throw std::invalid_argument("customPredicate is empty");
    }

    // Sorted queries require all results before ordering — fall back to queryProcesses.
    const bool needsSort =
        sortBy != ProcessSortField::pid || sortOrder != SortOrder::asc;
    // A PID lookup also uses queryProcesses to avoid enumerating all processes.
    if (filter.pidFilter || needsSort) {
        auto queryResult = queryProcesses(filter, sortBy, sortOrder);
        if (queryResult) {
            for (const auto& pInfo : queryResult.value()) {
                co_yield pInfo;
            }
        }
        co_return;
    }

    // Filter-only path: stream lazily without buffering all processes.
    auto pids = getPids();
    if (!pids) co_return;
    auto context = makeProcessRecordContext();
    for (int pid : *pids) {
        auto detailsResult = readProcessDetails(pid, context);
        if (!detailsResult) continue;
        const ProcessInfo& pInfo = detailsResult.value();

        if (!Internal::passesStaticFilters(filter, pInfo)) continue;

        if (filter.networkConnectionFilter) {
            auto connectionsResult = getNetworkConnections(pid);
            if (!connectionsResult ||
                !Internal::passesNetworkFilter(*filter.networkConnectionFilter, *connectionsResult)) {
                continue;
            }
        }

        co_yield pInfo;
    }
}

