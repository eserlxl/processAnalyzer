// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef ANALYZER_SYSTEM_MODEL_H
#define ANALYZER_SYSTEM_MODEL_H

#include <string>
#include <vector>
#include <chrono>
#include <cstdint>

namespace process_analyzer {

struct SystemMemoryInfo {
    unsigned long totalKB = 0;
    unsigned long freeKB = 0;
    unsigned long availableKB = 0;
    unsigned long buffersKB = 0;
    unsigned long cachedKB = 0;
    unsigned long swapTotalKB = 0;
    unsigned long swapFreeKB = 0;
};

struct SystemLoadAverage {
    double oneMin = 0.0;
    double fiveMin = 0.0;
    double fifteenMin = 0.0;
};

// Clock ticks since boot. The kernel counts `guest` in `user` too, and `guestNice` in `nice`.
struct SystemCpuStats {
    unsigned long long user = 0;
    unsigned long long nice = 0;
    unsigned long long system = 0;
    unsigned long long idle = 0;
    unsigned long long iowait = 0;
    unsigned long long irq = 0;
    unsigned long long softirq = 0;
    unsigned long long steal = 0;
    unsigned long long guest = 0;
    unsigned long long guestNice = 0;
};

struct SingleCpuUsage {
    int cpuId; // Zero-based core index: cpu0 → 0, cpu1 → 1, …; the aggregate "cpu " line is excluded.
    double cpuPercentage; // Usage for this specific CPU
};

struct PerCpuUsage {
    std::vector<SingleCpuUsage> cpuUsages; // One entry per logical CPU (cpu0, cpu1, …); the aggregate "cpu " line is excluded.
};

struct DiskIoDeviceStats {
    std::string deviceName; // e.g., "sda", "nvme0n1"
    uint64_t readsCompleted;
    uint64_t readsMerged;
    uint64_t sectorsRead;      // 512 bytes each
    uint64_t readTimeMs;
    uint64_t writesCompleted;
    uint64_t writesMerged;
    uint64_t sectorsWritten;   // 512 bytes each
    uint64_t writeTimeMs;
    uint64_t ioProgressMs;     // field 10: time spent doing I/Os (ms)
    uint64_t ioWeightedTimeMs; // field 11: weighted time spent doing I/Os (ms)
    uint64_t ioInProgress;     // field 9: I/Os currently in progress
};

struct DiskIoDeviceRates {
    std::string deviceName;
    double readsPerSec;
    double writesPerSec;
    double sectorsReadPerSec;    // 512 bytes each
    double sectorsWrittenPerSec; // 512 bytes each
};

struct NetworkInterfaceStats {
    std::string interfaceName; // e.g., "eth0", "lo"
    uint64_t rxBytes;
    uint64_t rxPackets;
    uint64_t rxErrors;
    uint64_t rxDropped;
    uint64_t txBytes;
    uint64_t txPackets;
    uint64_t txErrors;
    uint64_t txDropped;
    // ... more fields from /proc/net/dev as needed
};

struct NetworkInterfaceRates {
    std::string interfaceName;
    double rxBytesPerSec;
    double txBytesPerSec;
    double rxPacketsPerSec;
    double txPacketsPerSec;
};

struct SystemActivityStats {
    uint64_t interruptsTotal;
    std::vector<uint64_t> interruptsByNumber; // Counts since boot, indexed by interrupt number
    uint64_t contextSwitches;
    uint64_t processesForked; // Processes and threads created since boot
    // ... potentially other stats from /proc/stat
};

struct SystemActivityRates {
    double contextSwitchesPerSec;
    double interruptsPerSec;
    double processForkRate; // Processes and threads created per second
};

struct CpuSet {
    std::vector<int> cpus; // List of CPU core IDs (0-indexed)
    // Can add utility methods like `has(int cpu_id)`, `add(int cpu_id)`
};

struct MountPointInfo {
    std::string mountPoint; // e.g., "/"
    std::string filesystemType; // e.g., "ext4"
    std::string mountSource; // e.g., "/dev/sda1" or "overlay"
    unsigned long long totalSpaceBytes; // Total size in bytes
    unsigned long long freeSpaceBytes;  // Free size in bytes
    unsigned long long availableSpaceBytes; // Available size for unprivileged users in bytes
};

struct SystemInfo {
    std::chrono::seconds uptime{0};   // System uptime
    std::string kernelVersion;        // First line of /proc/version, e.g., "Linux version 5.15.0-76-generic (...) ..."
    std::string osName;               // e.g., "Ubuntu" (derived from /etc/os-release or similar)
    std::string hostname;             // System hostname
};

struct SystemCpuUsage {
    double cpuPercentage; // Use of all cores together between two samples (e.g., 50.5 for 50.5% CPU)
    double ioWaitPercentage = 0.0; // Idle time in which a process waited for a disk
    double stealPercentage = 0.0;  // Time that the host of a virtual machine used for others, part of cpuPercentage
};

} // namespace process_analyzer

#endif // ANALYZER_SYSTEM_MODEL_H
