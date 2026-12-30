// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/internal/filter_helpers.h"
#include "analyzer/internal/helpers.h"
#include <algorithm>
#include <regex>
#include <optional>
#include <string>

namespace process_analyzer {

namespace {

bool applyContainsFilter(const std::optional<std::string>& contains, const std::string& target) {
    return !contains || target.contains(*contains);
}

bool applyRegexFilter(const std::optional<std::regex>& regexPat, const std::string& target) {
    return !regexPat || std::regex_search(target, *regexPat);
}

template<typename T>
bool applyRangeFilter(const std::optional<T>& minVal,
                      const std::optional<T>& maxVal,
                      const T& val) {
    if (minVal && val < *minVal) return false;
    if (maxVal && val > *maxVal) return false;
    return true;
}

} // anonymous namespace

namespace Internal {

utils::Result<bool> passesFilters(const ProcessFilter& filter, const ProcessInfo& pInfo, SocketTableCache& sockets) {
    if (!passesStaticFilters(filter, pInfo)) return false;
    if (!filter.networkConnectionFilter && !filter.openFileContains && !filter.openFileRegex) return true;
    if (filter.openFileContains || filter.openFileRegex) {
        const auto directory = ProcessDirectory::open(sockets.procPath, pInfo.pid);
        if (!directory) return std::unexpected(directory.error());
        const auto found = directory->anyOpenFile(sockets.procPath, [&](const std::string& target) {
            return applyContainsFilter(filter.openFileContains, target) && applyRegexFilter(filter.openFileRegex, target);
        });
        if (!found || !*found) return found;
    }
    if (filter.networkConnectionFilter) {
        const auto found = sockets.matches(pInfo.pid, *filter.networkConnectionFilter);
        if (!found || !*found) return found;
    }

    // The PID may have changed hands since the process record was read.
    const auto current = ProcessDirectory::open(sockets.procPath, pInfo.pid)
        .and_then([](const auto& directory) { return directory.readStat(); });
    if (!current) return std::unexpected(current.error());
    return current->startTimeTicks == pInfo.startTimeTicks;
}

bool passesStaticFilters(const ProcessFilter& filter, const ProcessInfo& pInfo) {
    if (filter.pidFilter && pInfo.pid != *filter.pidFilter) return false;
    if (filter.ppidFilter && pInfo.ppid != *filter.ppidFilter) return false;
    if (filter.stateFilter && (pInfo.state.empty() || pInfo.state.front() != *filter.stateFilter)) return false;
    if (filter.uidFilter && (!pInfo.uidKnown || pInfo.uid != *filter.uidFilter)) return false;
    if (filter.userFilter && (!pInfo.uidKnown || pInfo.username != *filter.userFilter)) return false;
    if (!applyRangeFilter(filter.minThreads, filter.maxThreads, pInfo.threadCount)) return false;
    if (!applyRangeFilter(filter.minResidentMemoryKB, filter.maxResidentMemoryKB, pInfo.residentMemoryKB)) return false;
    if (!applyRangeFilter(filter.minVirtualMemoryKB, filter.maxVirtualMemoryKB, pInfo.virtualMemoryKB)) return false;
    if (!applyRangeFilter(filter.minPriority, filter.maxPriority, pInfo.priority)) return false;

    // An empty path is an unknown one, so a pattern such as "not below /usr" must not take it for a match.
    if ((filter.executablePathContains || filter.executablePathRegex) && pInfo.executablePath.empty()) return false;
    if ((filter.currentWorkingDirectoryContains || filter.currentWorkingDirectoryRegex) &&
        pInfo.currentWorkingDirectory.empty()) return false;
    if (!applyContainsFilter(filter.nameContains, pInfo.name)) return false;
    if (!applyRegexFilter(filter.nameRegex, pInfo.name)) return false;
    if (!applyContainsFilter(filter.cmdlineContains, pInfo.cmdline)) return false;
    if (!applyContainsFilter(filter.executablePathContains, pInfo.executablePath)) return false;
    if (!applyContainsFilter(filter.currentWorkingDirectoryContains, pInfo.currentWorkingDirectory)) return false;
    if (!applyRegexFilter(filter.cmdlineRegex, pInfo.cmdline)) return false;
    if (!applyRegexFilter(filter.executablePathRegex, pInfo.executablePath)) return false;
    if (!applyRegexFilter(filter.currentWorkingDirectoryRegex, pInfo.currentWorkingDirectory)) return false;
    if (filter.customPredicate && !(*filter.customPredicate)(pInfo)) return false;
    return true;
}

bool passesNetworkFilter(const ProcessFilter::NetworkFilterCriteria& netFilter,
                         std::span<const NetworkConnection> conns) {
    return std::ranges::any_of(conns, [&netFilter](const NetworkConnection& conn) {
        if (netFilter.localPort && conn.localPort != *netFilter.localPort) return false;
        if (netFilter.remotePort && conn.remotePort != *netFilter.remotePort) return false;
        if (netFilter.socketType && conn.socketType != *netFilter.socketType) return false;
        if (netFilter.addressFamily && conn.addressFamily != *netFilter.addressFamily) return false;
        if (netFilter.state && conn.state != *netFilter.state) return false;
        return applyContainsFilter(netFilter.localAddressContains, conn.localAddress) &&
               applyRegexFilter(netFilter.localAddressRegex, conn.localAddress) &&
               applyContainsFilter(netFilter.remoteAddressContains, conn.remoteAddress) &&
               applyRegexFilter(netFilter.remoteAddressRegex, conn.remoteAddress);
    });
}

} // namespace Internal

} // namespace process_analyzer
