// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "analyzer/network_model.h"
#include "analyzer/process_model.h"
#include "utils/scoped_fd.h"
#include "utils/string.h"
#include "utils/types.h"
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace process_analyzer {
class ProcessAnalyzer;
}

namespace process_analyzer::Internal { // NOLINT(readability-identifier-naming) -- existing internal namespace name used across analyzer sources

class ProcessDirectory {
public:
    ProcessDirectory(int directoryFd, pid_t processId) noexcept : fd(directoryFd), pid(processId) {}

    static utils::Result<ProcessDirectory> open(const std::filesystem::path& procPath, pid_t pid);
    [[nodiscard]] utils::Result<std::string> readFile(const char* name, std::size_t limit = std::string::npos) const;
    // The same, but `analyzerProcessNotFound` once the process has ended.
    [[nodiscard]] utils::Result<std::string> readOwnFile(const char* name) const;
    [[nodiscard]] utils::Result<std::string> readLink(const char* name) const;
    [[nodiscard]] utils::Result<bool> anyOpenFile(const std::filesystem::path& procPath,
                                                   const std::function<bool(const std::string&)>& match) const;
    [[nodiscard]] utils::Result<ProcessInfo> readStat(std::chrono::steady_clock::time_point* sampledAt = nullptr) const;
    // Fails only when the process has ended. Unreadable counters are no error, and `ioAvailable` stays false.
    [[nodiscard]] utils::Result<void> readIo(ProcessInfo& info) const;

private:
    utils::ScopedFd fd;
    pid_t pid;
};

utils::Result<std::string> readProcessFile(const std::filesystem::path& procPath, pid_t pid, const char* name);

// The PIDs must come from a listing of `procPath`: it samples a thread ID like a process, and a missing
// folder gives an empty result.
utils::Result<std::vector<ProcessUsage>> sampleListedProcesses(
    const std::filesystem::path& procPath, const std::vector<int>& pids,
    std::chrono::milliseconds duration, ProcessUsageMode mode);

struct ProcessRecordContext {
    std::optional<long long> bootTimeUnix;
    long clockTicksPerSecond;
    long long currentTimeUnix;
    std::unordered_map<uid_t, std::string> userNames;
    std::unordered_map<uid_t, int> failedLookups;

    std::string userName(uid_t uid);
};

ProcessRecordContext makeProcessRecordContext(const ProcessAnalyzer& analyzer);
utils::Result<ProcessInfo> readProcessDetails(const std::filesystem::path& procPath, int pid,
                                              ProcessRecordContext& context);
// Renews `context` before the first record. The caller can read further records of the same answer with it.
utils::Result<std::vector<ProcessInfo>> queryProcesses(
    const ProcessAnalyzer& analyzer, const ProcessFilter& filter, ProcessRecordContext& context,
    ProcessSortField sortBy, SortOrder sortOrder);
// The process and its descendants, level by level, each with its start ticks. Empty if there is no such process.
utils::Result<std::vector<std::pair<pid_t, long long>>> listProcessTree(const ProcessAnalyzer& analyzer, pid_t root);

// The sockets that pass the connection filter of one query, by network namespace. Another filter needs its own cache.
struct SocketTableCache {
    struct NamespaceTable {
        size_t nextFile = 0;
        std::unordered_set<uint64_t> inodes;
        std::chrono::steady_clock::time_point readAt;
    };

    const std::filesystem::path& procPath;
    std::chrono::steady_clock::duration maxTableAge = std::chrono::steady_clock::duration::max();
    std::unordered_map<std::string, NamespaceTable> tables = {}; // NOLINT(readability-redundant-member-init) -- GCC wants it for designated initializers

    utils::Result<bool> matches(pid_t pid, const ProcessFilter::NetworkFilterCriteria& filter);
};
// Whether an open socket of our own network namespace passes the filter, whoever holds it.
utils::Result<bool> hasOpenSocket(const std::filesystem::path& procPath,
                                  const ProcessFilter::NetworkFilterCriteria& filter);

std::error_code processDirectoryError(const std::filesystem::path& procPath, const std::error_code& ec);
bool isResourceExhaustion(const std::error_code& ec);
// Passes the name and the type (DT_...) of each entry to `visit` until that returns false.
// `std::filesystem::directory_iterator` ends the program when it gets no memory for a name.
utils::Result<void> visitEntries(const std::filesystem::path& path,
                                 const std::function<bool(const char* name, unsigned char type)>& visit);
// A stream for a text that is read or written in parts. When memory runs out, it throws, so that no part gets lost.
std::stringstream textStream(std::string text = {});
utils::Result<std::vector<std::pair<int, std::string>>> listNumericDirectories(
    const std::filesystem::path& path);
utils::Result<void> checkDirectory(const std::filesystem::path& path);
bool isNonLeaderThread(pid_t pid, std::string_view status);
// The kernel looks up the PID in our namespace, so the proc tree must use it too.
utils::Result<void> checkControlTarget(const std::filesystem::path& procPath, pid_t pid);
// The outcome of such a call: 0, or -1 with the reason in errno.
utils::Result<void> controlResult(long returned);
// The parts of a line between blanks.
std::vector<std::string_view> splitFields(std::string_view line);

template <typename T>
bool parseField(std::string_view field, T& out) {
    const auto value = utils::parseInteger<T>(field);
    if (value) out = *value;
    return value.has_value();
}

bool parseField(std::string_view field, double& out);
// Check every counter, including columns the record does not expose.
bool parseCounters(std::span<const std::string_view> fields, std::span<uint64_t* const> counters);

// Growth of a counter between two samples, 0 when it fell because it was restarted.
uint64_t counterDelta(uint64_t before, uint64_t after) noexcept;
// The same per second of the time that passed between the samples.
double counterRate(uint64_t before, uint64_t after, std::chrono::steady_clock::duration elapsed) noexcept;

} // namespace process_analyzer::Internal
