// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef CLI_COMMANDS_H
#define CLI_COMMANDS_H

#include <vector>
#include "analyzer/system_model.h"
#include "utils/types.h"

namespace process_analyzer {

struct ParsedArguments;
class ProcessAnalyzer;

// One reading of everything that `system` shows.
struct SystemReport {
    utils::Result<SystemInfo> info;
    utils::Result<SystemLoadAverage> loadAverage;
    utils::Result<SystemMemoryInfo> memory;
    utils::Result<std::vector<MountPointInfo>> disks;
    utils::Result<std::vector<NetworkInterfaceStats>> network;
    utils::Result<std::vector<DiskIoDeviceStats>> diskIo;
    utils::Result<SystemActivityStats> activity;
    utils::Result<SystemCpuStats> cpuStats; // Only the JSON report shows it.
    utils::Result<SystemCpuUsage> cpuUsage;
    utils::Result<PerCpuUsage> perCpuUsage;
    utils::Result<std::vector<NetworkInterfaceRates>> networkRates;
    utils::Result<std::vector<DiskIoDeviceRates>> diskIoRates;
    utils::Result<SystemActivityRates> activityRates;
};

// Exit status codes of the CLI, matching pgrep.
struct ExitStatus {
    static constexpr int ok = 0;
    static constexpr int noMatch = 1;
    static constexpr int usage = 2;
    static constexpr int error = 3;
};

// Print the report as text or as one JSON object. Parts that could not be read are named
// on standard error instead. Return ExitStatus::error if there is no part to print, else ExitStatus::ok.
int printSystemReport(const SystemReport& report, bool asJson);

// Show help if requested or execute the parsed command.
// Return the command's exit code, or ExitStatus::error if writing to standard output fails.
int runCommand(const ParsedArguments& args, ProcessAnalyzer& analyzer);

} // namespace process_analyzer

#endif // CLI_COMMANDS_H
