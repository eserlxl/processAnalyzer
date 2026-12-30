// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef ANALYZER_PROCESS_MODEL_H
#define ANALYZER_PROCESS_MODEL_H

#include <string>
#include <vector>
#include <optional>
#include <cstdint>
#include <regex>
#include <functional>
#include <sys/types.h>
#include "analyzer/network_model.h"

namespace process_analyzer {

struct ProcessInfo {
    pid_t pid = 0;
    pid_t ppid = 0;
    uid_t uid = 0;
    std::string username = "Unknown";
    std::string name = "Unknown";   // Name of the main thread; Linux cuts it to 15 bytes, except for kernel threads
    std::string state = "?";        // State letter as in ps, such as "R", "S" or "Z"
    long long residentMemoryKB = 0;
    long long virtualMemoryKB = 0;
    long long swapKB = 0;           // Private memory in swap, without shared memory
    long threadCount = 0;
    std::string cmdline;

    long long startTimeTicks = 0; // Process start time in clock ticks since system boot
    long long startTimeUnix = 0;  // Process start time as Unix timestamp (seconds since epoch)
    long long elapsedSeconds = 0; // Seconds since the process started
    std::string executablePath; // Path to the executable file (symlink /proc/<pid>/exe)
    std::string currentWorkingDirectory; // Current working directory (symlink /proc/<pid>/cwd)
    long long cpuUserTimeTicks = 0; // User mode CPU time in clock ticks
    long long cpuKernelTimeTicks = 0; // Kernel mode CPU time in clock ticks
    long long ioReadBytes = 0;      // Total bytes fetched from storage (read_bytes of /proc/<pid>/io)
    long long ioWriteBytes = 0;     // Total bytes handed over for storage, cancelled writes included (write_bytes of /proc/<pid>/io)
    int priority = 0;               // Kernel priority (stat field 18)
    int nice = 0;                   // Nice value (stat field 19), from -20 to 19
    // False when the values could not be read; they are only placeholders then.
    bool uidKnown = false;          // uid, username and swapKB
    bool ioAvailable = false;       // ioReadBytes and ioWriteBytes
    bool startTimeKnown = false;    // startTimeUnix and elapsedSeconds
};

enum class ProcessUsageMode : std::uint8_t { cpu, diskIo, cpuAndIo };

struct ProcessUsage {
    int pid;
    long long startTimeTicks;
    double cpuPercentage = 0.0; // Share of one CPU: four busy threads give 400
    long long readBytesPerSec = 0;
    long long writeBytesPerSec = 0;
    bool ioAvailable = false;
};

struct ThreadInfo {
    pid_t tid = 0;                // Thread ID (which is also the PID of the kernel's representation of the thread)
    std::string name;       // Thread name (from /proc/[pid]/task/[tid]/stat)
    std::string state = "?";      // Thread state (from /proc/[pid]/task/[tid]/stat)
    long long cpuUserTimeTicks = 0;    // User mode CPU time in clock ticks for this thread
    long long cpuKernelTimeTicks = 0;  // Kernel mode CPU time in clock ticks for this thread
    // ... potentially add more details like priority, context switches if needed
};

struct MemoryMapInfo {
    uint64_t startAddress = 0;
    uint64_t endAddress = 0;
    std::string permissions; // e.g., "r-xp"
    uint64_t offset = 0;
    std::string device;      // e.g., "08:01"
    uint64_t inode = 0;
    std::string pathname;    // e.g., "/usr/bin/ls" or "[stack]"
};

struct ResourceLimit {
    std::string resource;
    std::string softLimit; // "unlimited" or numerical value
    std::string hardLimit; // "unlimited" or numerical value
    std::string units;     // e.g., "bytes", "seconds"
};

struct ResourceLimitInfo {
    std::vector<ResourceLimit> limits;
};

struct CgroupEntry {
    int id = 0;
    std::string controllers; // Comma-separated list, e.g., "cpu,cpuacct"
    std::string path;        // Path within the cgroup hierarchy
};

struct CgroupInfo {
    std::vector<CgroupEntry> entries;
};

enum class OpenFileType : std::uint8_t {
    file,
    socket,
    pipe,
    anonInode,
    device,
    other,
    unknown,
};

struct OpenFileDescriptorInfo {
    int fd = -1;
    std::string path; // Target path of the symlink (e.g., filename, socket:[inode])
    OpenFileType type = OpenFileType::unknown; // Categorized type (File, Socket, Pipe, etc.)
    std::optional<uint64_t> sizeBytes = std::nullopt; // Length of a regular file; empty when unknown and in a saved proc tree
    // Additional info for sockets could be added here later if needed,
    // e.g., referencing NetworkConnection details via inode.
};

// Predicate for filtering processes
using ProcessPredicate = std::function<bool(const ProcessInfo&)>;

// One connection of the process must match all of these. Clang 19 cannot construct a struct inside ProcessFilter through
// std::optional when its members have default values, so this one stands outside.
struct NetworkFilterCriteria {
    std::optional<uint16_t> localPort = std::nullopt;
    std::optional<uint16_t> remotePort = std::nullopt;
    std::optional<std::string> localAddressContains = std::nullopt;
    std::optional<std::regex> localAddressRegex = std::nullopt;
    std::optional<std::string> remoteAddressContains = std::nullopt; // Substring match
    std::optional<std::regex> remoteAddressRegex = std::nullopt;    // Regex match
    std::optional<SocketType> socketType = std::nullopt;
    std::optional<AddressFamily> addressFamily = std::nullopt;
    std::optional<std::string> state = std::nullopt;    // Exact name in capital letters, such as "LISTEN" or "ESTABLISHED"
};

// Every member has a default value, so a program with -Wextra can name single filters: ProcessFilter{.nameContains = "bash"}.
struct ProcessFilter {
    using NetworkFilterCriteria = process_analyzer::NetworkFilterCriteria;

    std::optional<std::string> nameContains = std::nullopt;
    std::optional<std::regex> nameRegex = std::nullopt;
    std::optional<std::string> userFilter = std::nullopt;
    std::optional<char> stateFilter = std::nullopt;

    std::optional<long> minThreads = std::nullopt;
    std::optional<long> maxThreads = std::nullopt;
    std::optional<long long> minResidentMemoryKB = std::nullopt;
    std::optional<long long> maxResidentMemoryKB = std::nullopt;
    std::optional<long long> minVirtualMemoryKB = std::nullopt;
    std::optional<long long> maxVirtualMemoryKB = std::nullopt;

    std::optional<std::string> cmdlineContains = std::nullopt;
    std::optional<std::regex> cmdlineRegex = std::nullopt;
    std::optional<std::string> executablePathContains = std::nullopt;
    std::optional<std::regex> executablePathRegex = std::nullopt;
    std::optional<std::string> currentWorkingDirectoryContains = std::nullopt;
    std::optional<std::regex> currentWorkingDirectoryRegex = std::nullopt;
    std::optional<std::string> openFileContains = std::nullopt;
    std::optional<std::regex> openFileRegex = std::nullopt;

    std::optional<uint32_t> uidFilter = std::nullopt;
    std::optional<int> minPriority = std::nullopt;
    std::optional<int> maxPriority = std::nullopt;
    std::optional<pid_t> ppidFilter = std::nullopt;

    std::optional<NetworkFilterCriteria> networkConnectionFilter = std::nullopt;

    std::optional<ProcessPredicate> customPredicate = std::nullopt;
    std::optional<pid_t> pidFilter = std::nullopt;
};

enum class ProcessSortField : std::uint8_t {
    pid,
    ppid,
    rss,
    vmsize,
    startTime,
    cpuTime,
    name,
    executablePath,
    cmdline,
    uid,
    user,
    state,

    threads,
    cwd,
    cpuUserTime,
    cpuKernelTime,
    ioReadBytes,
    ioWriteBytes,
    priority,
    swap,
};

enum class SortOrder : std::uint8_t {
    asc,
    desc,
};

} // namespace process_analyzer

#endif // ANALYZER_PROCESS_MODEL_H
