// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "cli/summary.h"
#include "cli/output.h" // jsonEscape

#include <iomanip>
#include <ostream>

namespace process_analyzer {

ProcessSummary summarizeProcesses(const std::vector<ProcessInfo>& processes) {
    ProcessSummary summary;
    summary.processCount = processes.size();
    for (const auto& info : processes) {
        ++summary.countByState[info.state];
        if (info.state == "Z") {
            ++summary.zombieCount;
        }
        summary.totalThreads += info.threadCount;
        summary.totalResidentMemoryKB += info.residentMemoryKB;
        summary.totalVirtualMemoryKB += info.virtualMemoryKB;
    }
    return summary;
}

void printProcessSummary(const ProcessSummary& summary, bool asJson, std::string_view reportTime, std::ostream& out) {
    if (asJson) {
        out << "{";
        if (!reportTime.empty()) out << R"("report_time": ")" << jsonEscape(reportTime) << R"(", )";
        out << "\"process_count\": " << summary.processCount << ", \"by_state\": {";
        bool first = true;
        for (const auto& [state, count] : summary.countByState) {
            if (!first) { out << ", "; }
            first = false;
            out << "\"" << jsonEscape(state) << "\": " << count;
        }
        out << "}, \"zombie_count\": " << summary.zombieCount
            << ", \"total_threads\": " << summary.totalThreads
            << ", \"total_rss_kb\": " << summary.totalResidentMemoryKB
            << ", \"total_vm_kb\": " << summary.totalVirtualMemoryKB;
        if (summary.socketFound) out << ", \"socket_found\": " << (*summary.socketFound ? "true" : "false");
        out << "}\n";
        return;
    }

    constexpr int labelWidth = 18;
    constexpr int stateColWidth = 6;
    constexpr unsigned long kbPerMib = 1024;
    const auto savedFlags = out.flags();
    out << "=== Process Summary" << (summary.filtered ? " (filtered)" : "") << " ===\n";
    out << std::left << std::setw(labelWidth) << "Total processes:" << summary.processCount << "\n";
    out << "\nBy state:\n";
    for (const auto& [state, count] : summary.countByState) {
        out << "  " << std::left << std::setw(stateColWidth - 1) << escapeForTerminal(state)
            << ' ' << count << "\n";
    }
    out << "\n" << std::left << std::setw(labelWidth) << "Zombies:" << summary.zombieCount << "\n";
    out << std::left << std::setw(labelWidth) << "Total threads:" << summary.totalThreads << "\n";
    out << std::left << std::setw(labelWidth) << "Total RSS:"
        << summary.totalResidentMemoryKB << " KB ("
        << summary.totalResidentMemoryKB / static_cast<long long>(kbPerMib) << " MiB)\n";
    out << std::left << std::setw(labelWidth) << "Total VM:"
        << summary.totalVirtualMemoryKB << " KB ("
        << summary.totalVirtualMemoryKB / static_cast<long long>(kbPerMib) << " MiB)\n";
    out.flags(savedFlags);
}

} // namespace process_analyzer
