// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "analyzer/process_model.h"
#include "analyzer/network_model.h"
#include "utils/types.h"
#include <span>

namespace process_analyzer::Internal { // NOLINT(readability-identifier-naming) -- existing internal namespace name used across analyzer sources

struct SocketTableCache;

[[nodiscard]] utils::Result<bool> passesFilters(const ProcessFilter& filter, const ProcessInfo& pInfo,
                                               SocketTableCache& sockets);

// Checks every condition that needs only the process record.
[[nodiscard]] bool passesStaticFilters(const ProcessFilter& filter, const ProcessInfo& pInfo);

// Returns true if at least one connection in `conns` satisfies all criteria in netFilter.
[[nodiscard]] bool passesNetworkFilter(
    const ProcessFilter::NetworkFilterCriteria& netFilter,
    std::span<const NetworkConnection> conns
);

} // namespace process_analyzer::Internal
