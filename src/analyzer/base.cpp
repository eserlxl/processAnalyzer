// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/internal/filter_helpers.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility> // For std::move
#include <vector>

// At -O1 and -O2, GCC 16 inlines the operator new of std::generator, but not its operator delete, and takes the pair
// for a mismatch.
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"

namespace process_analyzer {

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
    if (const auto parent = Internal::ProcessDirectory::open(procPath, pid); !parent) {
        if (parent.error() == utils::UtilsError::analyzerProcessNotFound) return std::vector<ProcessInfo>{};
        return std::unexpected(parent.error());
    }
    ProcessFilter filter;
    filter.ppidFilter = pid;
    auto children = queryProcesses(filter);
    if (children) std::erase_if(*children, [pid](const ProcessInfo& process) { return process.pid == pid; });
    return children;
}

utils::Result<std::vector<std::pair<pid_t, long long>>> Internal::listProcessTree(const ProcessAnalyzer& analyzer,
                                                                                  pid_t root) {
    if (const auto directory = ProcessDirectory::open(analyzer.getProcPath(), root); !directory) {
        if (directory.error() == utils::UtilsError::analyzerProcessNotFound) return {};
        return std::unexpected(directory.error());
    }
    const auto readStat = [&](pid_t pid) {
        return ProcessDirectory::open(analyzer.getProcPath(), pid)
            .and_then([](const auto& directory) { return directory.readStat(); });
    };
    const auto pids = analyzer.getPids();
    if (!pids) return std::unexpected(pids.error());
    // The PIDs are in order, so the children of each parent are too.
    std::unordered_map<pid_t, std::vector<std::pair<pid_t, long long>>> childrenByParent;
    childrenByParent.reserve(pids->size());
    for (const int pid : *pids) {
        const auto process = readStat(pid);
        if (process) childrenByParent[process->ppid].emplace_back(pid, process->startTimeTicks);
        else if (isResourceExhaustion(process.error())) return std::unexpected(process.error());
    }

    std::vector<std::pair<pid_t, long long>> tree;
    const auto rootStat = readStat(root);
    if (rootStat) tree.emplace_back(root, rootStat->startTimeTicks);
    else if (rootStat.error() != std::errc::no_such_process &&
             rootStat.error() != std::errc::no_such_file_or_directory) return std::unexpected(rootStat.error());

    // The root counts as visited, so a loop never lists it as its own descendant.
    std::unordered_set<pid_t> visited{root};
    for (std::size_t next = 0; next < tree.size(); ++next) {
        const auto [parent, parentStart] = tree[next];
        for (const auto& child : childrenByParent[parent]) {
            // A child with an earlier start belongs to a former process with the PID of this parent.
            if (child.second >= parentStart && visited.insert(child.first).second) tree.push_back(child);
        }
    }
    return tree;
}

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::getAllDescendantProcesses(int pid) const {
    auto tree = Internal::listProcessTree(*this, pid);
    if (!tree) return std::unexpected(tree.error());
    if (tree->size() < 2) return {}; // At most the process itself.
    std::ranges::sort(*tree);

    std::unordered_map<pid_t, std::vector<ProcessInfo>> childrenByParent;
    auto context = Internal::makeProcessRecordContext(*this);
    for (const auto& [child, startTicks] : *tree) {
        if (child == pid) continue;
        auto process = Internal::readProcessDetails(procPath, child, context);
        if (process && process->startTimeTicks == startTicks) {
            childrenByParent[process->ppid].push_back(std::move(*process));
        } else if (!process && Internal::isResourceExhaustion(process.error())) {
            return std::unexpected(process.error());
        }
    }

    // When a parent ends meanwhile, another process adopts its children. It can be in the tree or outside.
    std::vector<ProcessInfo> descendants = std::move(childrenByParent[pid]);
    for (std::size_t next = 0; next < descendants.size(); ++next) {
        auto children = childrenByParent.extract(descendants[next].pid);
        if (children) std::ranges::move(children.mapped(), std::back_inserter(descendants));
    }
    return descendants;
}

utils::Result<std::vector<ProcessInfo>> ProcessAnalyzer::snapshot() const {
    return queryProcesses();
}

std::generator<ProcessInfo> ProcessAnalyzer::streamProcessesFrom(ProcessAnalyzer analyzer) {
    auto pids = analyzer.getPids();
    if (!pids) co_return;
    auto context = Internal::makeProcessRecordContext(analyzer);
    for (int pid : *pids) {
        context.currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        auto detailsResult = Internal::readProcessDetails(analyzer.procPath, pid, context);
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
    auto context = Internal::makeProcessRecordContext(analyzer);
    // The caller can take any time between two matches, so a later process can use a socket that is too new for old tables.
    constexpr std::chrono::milliseconds maxTableAge{100};
    Internal::SocketTableCache sockets{.procPath = analyzer.procPath, .maxTableAge = maxTableAge};
    for (int pid : *pids) {
        context.currentTimeUnix = std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        auto detailsResult = Internal::readProcessDetails(analyzer.procPath, pid, context);
        if (detailsResult && Internal::passesFilters(filter, *detailsResult, sockets).value_or(false)) {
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

} // namespace process_analyzer
