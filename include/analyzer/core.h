// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <string>
#include <string_view>
#include <vector>
#include <optional>
#include <functional>
#include <cstdint>
#include <chrono>
#include <map>
#include <filesystem>
#include <system_error>
#include <version>
#if !defined(__cpp_lib_generator) || !defined(__cpp_lib_expected)
#error "processAnalyzer needs std::generator and std::expected (C++23): GCC 14 or newer, or Clang 19 or newer with libstdc++ 14."
#endif
#include <generator>
#include <regex>

#include "../utils/types.h" // An application can have a utils/types.h of its own.
#include "analyzer/process_model.h"
#include "analyzer/system_model.h"
#include "analyzer/network_model.h"

namespace Internal { // NOLINT(readability-identifier-naming) -- existing internal namespace name used across analyzer sources
struct ProcessRecordContext;
}

class ProcessAnalyzer {
public:
    explicit ProcessAnalyzer(std::filesystem::path procPath = "/proc");

    // For testing purposes
    void setProcPath(const std::filesystem::path& newPath);

    [[nodiscard]] const std::filesystem::path& getProcPath() const;

    //- Core Process Information
    [[nodiscard]] utils::Result<std::vector<int>> getPids() const;
    [[nodiscard]] utils::Result<ProcessInfo> getProcessDetails(int pid) const;
    [[nodiscard]] utils::Result<std::vector<ProcessInfo>> snapshot() const;

    //- Process Hierarchy and Relationships
    [[nodiscard]] utils::Result<ProcessInfo> getParentProcess(int pid) const;
    [[nodiscard]] utils::Result<std::vector<ProcessInfo>> getChildProcesses(int pid) const;
    [[nodiscard]] utils::Result<std::vector<ProcessInfo>> getAllDescendantProcesses(int pid) const;

    //- Detailed Process Context
    [[nodiscard]] utils::Result<std::vector<ThreadInfo>> getProcessThreads(int pid) const;
    [[nodiscard]] utils::Result<std::vector<std::string>> getProcessEnvironment(int pid) const;
    [[nodiscard]] utils::Result<std::vector<MemoryMapInfo>> getProcessMemoryMaps(int pid) const;
    [[nodiscard]] utils::Result<ResourceLimitInfo> getProcessResourceLimits(int pid) const;
    [[nodiscard]] utils::Result<CgroupInfo> getProcessCgroupInfo(int pid) const;
    [[nodiscard]] utils::Result<std::vector<OpenFileDescriptorInfo>> getProcessOpenFileDetails(int pid) const;
    [[nodiscard]] utils::Result<std::vector<NetworkConnection>> getNetworkConnections(int pid) const;

    //- System-wide Information & Statistics
    [[nodiscard]] utils::Result<SystemInfo> getSystemInfo() const;
    [[nodiscard]] utils::Result<long long> getSystemBootTimeUnix() const;
    static utils::Result<long> getSystemClockTicksPerSecond();
    [[nodiscard]] utils::Result<SystemCpuStats> getSystemCpuStats() const;
    [[nodiscard]] utils::Result<SystemCpuUsage> getSystemCpuUsage(std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<PerCpuUsage> getPerCpuUsage(std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<SystemMemoryInfo> getSystemMemoryInfo() const;
    [[nodiscard]] utils::Result<SystemLoadAverage> getSystemLoadAverage() const;
    [[nodiscard]] utils::Result<std::vector<MountPointInfo>> getSystemDiskUsage() const;
    [[nodiscard]] utils::Result<std::vector<DiskIoDeviceStats>> getSystemDiskIoStats() const;
    [[nodiscard]] utils::Result<std::vector<DiskIoDeviceRates>> getSystemDiskIoRates(std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<std::vector<NetworkInterfaceStats>> getNetworkInterfaceStats() const;
    [[nodiscard]] utils::Result<std::vector<NetworkInterfaceRates>> getNetworkInterfaceRates(std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<SystemActivityStats> getSystemActivityStats() const;
    [[nodiscard]] utils::Result<SystemActivityRates> getSystemActivityRates(std::chrono::milliseconds duration) const;

    //- Process Query & Filtering
    [[nodiscard]] utils::Result<std::vector<ProcessInfo>> queryProcesses(
        const ProcessFilter& filter = {},
        ProcessSortField sortBy = ProcessSortField::pid,
        SortOrder sortOrder = SortOrder::asc
    ) const;

    //- Process Control
    [[nodiscard]] utils::Result<void> sendSignal(int pid, int signal) const;

    //- Process Performance. Priority and affinity belong to a thread: for a process, its main thread.
    [[nodiscard]] utils::Result<void> setProcessPriority(int pid, int niceValue) const;
    [[nodiscard]] utils::Result<CpuSet> getProcessCpuAffinity(int pid) const;
    [[nodiscard]] utils::Result<void> setProcessCpuAffinity(int pid, const CpuSet& affinity) const;
    [[nodiscard]] utils::Result<std::vector<ProcessUsage>> getProcessUsage(
        const std::vector<int>& pids, std::chrono::milliseconds duration,
        ProcessUsageMode mode = ProcessUsageMode::cpuAndIo) const;
    [[nodiscard]] utils::Result<ProcessCpuUsage> getProcessCpuUsage(int pid, std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<std::vector<ProcessCpuUsage>> getAllProcessesCpuUsage(std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<ProcessDiskIoUsage> getProcessDiskIoUsage(int pid, std::chrono::milliseconds duration) const;
    [[nodiscard]] utils::Result<std::vector<ProcessDiskIoUsage>> getAllProcessesDiskIoUsage(std::chrono::milliseconds duration) const;

    //- C++23 Streaming API (Generators)
    // The ProcessAnalyzer instance must outlive the returned generator.
    [[nodiscard]] std::generator<int> streamPids() const;
    [[nodiscard]] std::generator<ProcessInfo> streamProcesses() const;
    // The generator owns its filter and validates it when iteration begins.
    [[nodiscard]] std::generator<ProcessInfo> streamQueryProcesses(
        ProcessFilter filter = {},
        ProcessSortField sortBy = ProcessSortField::pid,
        SortOrder sortOrder = SortOrder::asc
    ) const;

private:
    [[nodiscard]] Internal::ProcessRecordContext makeProcessRecordContext() const;
    [[nodiscard]] utils::Result<ProcessInfo> readProcessDetails(int pid, Internal::ProcessRecordContext& context) const;

    std::filesystem::path procPath;
};

