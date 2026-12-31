// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "cli/commands.h"

#include <chrono>
#include <expected>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

using namespace process_analyzer;

namespace {

struct Printed {
    int exitCode = 0;
    std::string out;
    std::string err;
};

Printed print(const SystemReport& report, bool asJson) {
    testing::internal::CaptureStdout();
    testing::internal::CaptureStderr();
    Printed printed{.exitCode = printSystemReport(report, asJson), .out = {}, .err = {}};
    printed.out = testing::internal::GetCapturedStdout();
    printed.err = testing::internal::GetCapturedStderr();
    return printed;
}

SystemReport unreadableReport() {
    const auto denied = std::unexpected(std::make_error_code(std::errc::permission_denied));
    return {
        .info = denied, .loadAverage = denied, .memory = denied, .disks = denied,
        .network = denied, .diskIo = denied, .activity = denied, .cpuStats = denied, .cpuUsage = denied,
        .perCpuUsage = denied, .networkRates = denied, .diskIoRates = denied, .activityRates = denied,
    };
}

} // namespace

// No value occurs twice, so a value in the wrong place shows.
TEST(SystemReportTest, ShowsEveryValue) {
    constexpr unsigned long long gib = 1024ULL * 1024 * 1024;
    const SystemReport report{
        .info = SystemInfo{
            .uptime = std::chrono::seconds{93784}, .kernelVersion = "Linux version 6.0.0-test", .osName = "Test OS", .hostname = "host",
        },
        .loadAverage = SystemLoadAverage{.oneMin = 0.25, .fiveMin = 1.5, .fifteenMin = 17.75},
        .memory = SystemMemoryInfo{
            .totalKB = 16777216, .freeKB = 2097152, .availableKB = 8388608, .buffersKB = 524288, .cachedKB = 4194304,
            .swapTotalKB = 3145728, .swapFreeKB = 1048576,
        },
        .disks = std::vector<MountPointInfo>{
            {.mountPoint = "/", .filesystemType = "ext4", .mountSource = "/dev/sda1",
             .totalSpaceBytes = 400 * gib, .freeSpaceBytes = 300 * gib, .availableSpaceBytes = 200 * gib,},
            {.mountPoint = "/boot", .filesystemType = "vfat", .mountSource = "/dev/sda2",
             .totalSpaceBytes = 7 * gib, .freeSpaceBytes = 6 * gib, .availableSpaceBytes = 5 * gib,},
        },
        .network = std::vector<NetworkInterfaceStats>{
            {.interfaceName = "网", .rxBytes = 101, .rxPackets = 102, .rxErrors = 103, .rxDropped = 104,
             .txBytes = 105, .txPackets = 106, .txErrors = 107, .txDropped = 108,},
            {.interfaceName = "br-0123456789ab", .rxBytes = 99999999999999, .rxPackets = 202, .rxErrors = 203, .rxDropped = 204,
             .txBytes = 205, .txPackets = 206, .txErrors = 207, .txDropped = 208,},
        },
        .diskIo = std::vector<DiskIoDeviceStats>{
            {.deviceName = "盘1", .readsCompleted = 501, .readsMerged = 502, .sectorsRead = 503, .readTimeMs = 504,
             .writesCompleted = 505, .writesMerged = 506, .sectorsWritten = 507, .writeTimeMs = 508,
             .ioProgressMs = 509, .ioWeightedTimeMs = 510, .ioInProgress = 511,},
            {.deviceName = "nvme0n1", .readsCompleted = 601, .readsMerged = 602, .sectorsRead = 603, .readTimeMs = 604,
             .writesCompleted = 605, .writesMerged = 606, .sectorsWritten = 607, .writeTimeMs = 608,
             .ioProgressMs = 609, .ioWeightedTimeMs = 610, .ioInProgress = 611,},
        },
        .activity = SystemActivityStats{
            .interruptsTotal = 901, .interruptsByNumber = {902}, .contextSwitches = 903, .processesForked = 904,
        },
        .cpuStats = SystemCpuStats{
            .user = 1001, .nice = 1002, .system = 1003, .idle = 1004, .iowait = 1005,
            .irq = 1006, .softirq = 1007, .steal = 1008, .guest = 1009, .guestNice = 1010,
        },
        .cpuUsage = SystemCpuUsage{.cpuPercentage = 37.5, .ioWaitPercentage = 12.5, .stealPercentage = 2.5},
        .perCpuUsage = PerCpuUsage{{{.cpuId = 0, .cpuPercentage = 62.5}, {.cpuId = 5, .cpuPercentage = 12.5}}},
        .networkRates = std::vector<NetworkInterfaceRates>{
            {.interfaceName = "网", .rxBytesPerSec = 301.75, .txBytesPerSec = 302.75, .rxPacketsPerSec = 303.75, .txPacketsPerSec = 304.75},
            {.interfaceName = "br-0123456789ab", .rxBytesPerSec = 401, .txBytesPerSec = 402, .rxPacketsPerSec = 403, .txPacketsPerSec = 404},
        },
        .diskIoRates = std::vector<DiskIoDeviceRates>{
            {.deviceName = "盘1", .readsPerSec = 701.25, .writesPerSec = 702.25, .sectorsReadPerSec = 703.25, .sectorsWrittenPerSec = 704.25},
            {.deviceName = "nvme0n1", .readsPerSec = 801, .writesPerSec = 802, .sectorsReadPerSec = 803, .sectorsWrittenPerSec = 804},
        },
        .activityRates = SystemActivityRates{.contextSwitchesPerSec = 905.25, .interruptsPerSec = 906.25, .processForkRate = 907.25},
    };

    const auto text = print(report, /*asJson=*/false);
    EXPECT_EQ(text.exitCode, ExitStatus::ok);
    EXPECT_EQ(text.err, "");
    EXPECT_EQ(text.out, R"(=== System Information ===
Hostname:           host
OS:                 Test OS
Kernel:             Linux version 6.0.0-test
Uptime:             1d 2h 3m 4s

=== Load Average ===
1 min:              0.25
5 min:              1.5
15 min:             17.75

=== CPU Usage (200 ms sample) ===
Total:              37.5%
I/O wait:           12.5%
Steal:              2.5%
Core 0:             62.5%
Core 5:             12.5%

=== Memory (MiB) ===
Total:              16384
Free:               2048
Available:          8192 (usable by new programs)
Buffers:            512
Cached:             4096
Swap Total:         3072
Swap Free:          1024

=== Disk Usage ===
     Total       Free      Avail Mount Point              Device
------------------------------------------------------------------------------
 400.0 GiB  300.0 GiB  200.0 GiB /                        /dev/sda1
   7.0 GiB    6.0 GiB    5.0 GiB /boot                    /dev/sda2

=== Network Interfaces ===
Interface             RX Bytes       TX Bytes     RX Packets     TX Packets
---------------------------------------------------------------------------
网                         101            105            102            106
br-0123456789ab 99999999999999            205            202            206

=== Network Interface Rates (200 ms sample) ===
Interface             RX bytes/s       TX bytes/s
-------------------------------------------------
网                           302              303
br-0123456789ab              401              402

=== Disk I/O Stats ===
Device                  Reads         Writes     Rd Sectors     Wr Sectors
--------------------------------------------------------------------------
盘1                       501            505            503            507
nvme0n1                   601            605            603            607

=== Disk I/O Rates (200 ms sample) ===
Device                Reads/s       Writes/s
--------------------------------------------
盘1                     701.2          702.2
nvme0n1                 801.0          802.0

=== System Activity ===
Context Switches:   903
Interrupts:         901
Forks:              904

=== System Activity Rates (200 ms sample) ===
Context Switches/s: 905.2
Interrupts/s:       906.2
Forks/s:            907.2
)");
    const auto json = print(report, /*asJson=*/true);
    EXPECT_EQ(json.exitCode, ExitStatus::ok);
    EXPECT_EQ(json.err, "");
    EXPECT_EQ(json.out,
        "{\n"
        R"(  "system_info": {"hostname": "host", "os_name": "Test OS", "kernel_version": "Linux version 6.0.0-test", "uptime_seconds": 93784},)" "\n"
        R"(  "load_average": {"one": 0.25, "five": 1.5, "fifteen": 17.75},)" "\n"
        R"(  "cpu_usage_percent": 37.5, "cpu_iowait_percent": 12.5, "cpu_steal_percent": 2.5,)" "\n"
        R"(  "per_cpu": [{"cpu_id": 0, "usage_percent": 62.5}, {"cpu_id": 5, "usage_percent": 12.5}],)" "\n"
        R"(  "cpu_ticks": {"user": 1001, "nice": 1002, "system": 1003, "idle": 1004, "iowait": 1005, )"
        R"("irq": 1006, "softirq": 1007, "steal": 1008, "guest": 1009, "guest_nice": 1010},)" "\n"
        R"(  "memory_kb": {"total": 16777216, "free": 2097152, "available": 8388608, "buffers": 524288, "cached": 4194304, )"
        R"("swap_total": 3145728, "swap_free": 1048576},)" "\n"
        R"(  "disk_usage": [{"mount_source": "/dev/sda1", "mount_point": "/", "filesystem_type": "ext4", )"
        R"("total_bytes": 429496729600, "free_bytes": 322122547200, "available_bytes": 214748364800}, )"
        R"({"mount_source": "/dev/sda2", "mount_point": "/boot", "filesystem_type": "vfat", )"
        R"("total_bytes": 7516192768, "free_bytes": 6442450944, "available_bytes": 5368709120}],)" "\n"
        R"(  "network_interfaces": [{"interface": "网", "rx_bytes": 101, "tx_bytes": 105, "rx_packets": 102, "tx_packets": 106, )"
        R"("rx_errors": 103, "tx_errors": 107, "rx_dropped": 104, "tx_dropped": 108}, )"
        R"({"interface": "br-0123456789ab", "rx_bytes": 99999999999999, "tx_bytes": 205, "rx_packets": 202, "tx_packets": 206, )"
        R"("rx_errors": 203, "tx_errors": 207, "rx_dropped": 204, "tx_dropped": 208}],)" "\n"
        R"(  "network_interface_rates": [{"interface": "网", "rx_bytes_per_sec": 301.75, "tx_bytes_per_sec": 302.75, )"
        R"("rx_packets_per_sec": 303.75, "tx_packets_per_sec": 304.75}, )"
        R"({"interface": "br-0123456789ab", "rx_bytes_per_sec": 401, "tx_bytes_per_sec": 402, )"
        R"("rx_packets_per_sec": 403, "tx_packets_per_sec": 404}],)" "\n"
        R"(  "disk_io_stats": [{"device": "盘1", "reads_completed": 501, "writes_completed": 505, "sectors_read": 503, "sectors_written": 507, )"
        R"("reads_merged": 502, "writes_merged": 506, "read_time_ms": 504, "write_time_ms": 508, )"
        R"("ios_in_progress": 511, "io_time_ms": 509, "weighted_io_time_ms": 510}, )"
        R"({"device": "nvme0n1", "reads_completed": 601, "writes_completed": 605, "sectors_read": 603, "sectors_written": 607, )"
        R"("reads_merged": 602, "writes_merged": 606, "read_time_ms": 604, "write_time_ms": 608, )"
        R"("ios_in_progress": 611, "io_time_ms": 609, "weighted_io_time_ms": 610}],)" "\n"
        R"(  "disk_io_rates": [{"device": "盘1", "reads_per_sec": 701.25, "writes_per_sec": 702.25, )"
        R"("sectors_read_per_sec": 703.25, "sectors_written_per_sec": 704.25}, )"
        R"({"device": "nvme0n1", "reads_per_sec": 801, "writes_per_sec": 802, )"
        R"("sectors_read_per_sec": 803, "sectors_written_per_sec": 804}],)" "\n"
        R"(  "system_activity": {"context_switches": 903, "interrupts": 901, "forks": 904},)" "\n"
        R"(  "system_activity_rates": {"context_switches_per_sec": 905.25, "interrupts_per_sec": 906.25, "forks_per_sec": 907.25})" "\n"
        "}\n");
}

TEST(SystemReportTest, PadsNamesByTerminalColumns) {
    auto report = unreadableReport();
    auto& disk = report.disks.emplace().emplace_back();
    disk.mountPoint = "/सीता";
    disk.mountSource = "/dev/sda";
    report.network.emplace().emplace_back().interfaceName = "किरण";
    report.networkRates.emplace().emplace_back().interfaceName = "किरण";
    report.diskIo.emplace().emplace_back().deviceName = "सीता/सीता";
    report.diskIoRates.emplace().emplace_back().deviceName = "dev\x1b[31m-red";

    const auto text = print(report, /*asJson=*/false);
    EXPECT_TRUE(text.out.contains("/सीता" + std::string(20, ' ') + "/dev/sda\n")) << text.out;
    EXPECT_TRUE(text.out.contains("\nकिरण" + std::string(25, ' ') + "0 ")) << text.out;
    EXPECT_TRUE(text.out.contains("\nकिरण" + std::string(27, ' ') + "0 ")) << text.out;
    EXPECT_TRUE(text.out.contains("\nसीता/सीता" + std::string(19, ' ') + "0 ")) << text.out;
    EXPECT_TRUE(text.out.contains("\nDevice" + std::string(17, ' ') + "Reads/s")) << text.out; // 15 columns for the name
    EXPECT_TRUE(text.out.contains("\ndev\\x1b[31m-red" + std::string(12, ' ') + "0.0 ")) << text.out;
}

TEST(SystemReportTest, AlignsLargeCountersAndLongNames) {
    auto report = unreadableReport();
    report.network = std::vector<NetworkInterfaceStats>{
        {.interfaceName = "eth0", .rxBytes = 1000000000000000, .rxPackets = 30, .rxErrors = 0, .rxDropped = 0,
         .txBytes = 20, .txPackets = 40, .txErrors = 0, .txDropped = 0},
        {.interfaceName = "eth1", .rxBytes = 50, .rxPackets = 70, .rxErrors = 0, .rxDropped = 0,
         .txBytes = 60, .txPackets = 80, .txErrors = 0, .txDropped = 0},
    };

    // Only the column of the large counter grows, so the table still fits into 80 columns.
    EXPECT_EQ(print(report, /*asJson=*/false).out,
        "\n=== Network Interfaces ===\n"
        "Interface               RX Bytes       TX Bytes     RX Packets     TX Packets\n"
        "-----------------------------------------------------------------------------\n"
        "eth0            1000000000000000             20             30             40\n"
        "eth1                          50             60             70             80\n");

    report.network->front().txBytes = 200000000000000;
    report.network->back().rxPackets = 18446744073709551615ULL;
    report.network->back().txPackets = 80000000000000000;
    EXPECT_EQ(print(report, /*asJson=*/false).out,
        "\n=== Network Interfaces ===\n"
        "Interface               RX Bytes        TX Bytes           RX Packets        TX Packets\n"
        "---------------------------------------------------------------------------------------\n"
        "eth0            1000000000000000 200000000000000                   30                40\n"
        "eth1                          50              60 18446744073709551615 80000000000000000\n");

    report = unreadableReport();
    auto& disks = report.diskIo.emplace();
    disks.resize(3);
    disks[0].deviceName = "sda";
    disks[0].sectorsRead = 100000000000000;
    disks[1].deviceName = "etherd/e10.10p10";
    disks[1].sectorsWritten = 7;
    disks[2].deviceName = "sdb";
    EXPECT_EQ(print(report, /*asJson=*/false).out,
        "\n=== Disk I/O Stats ===\n"
        "Device                    Reads         Writes      Rd Sectors     Wr Sectors\n"
        "-----------------------------------------------------------------------------\n"
        "sda                           0              0 100000000000000              0\n"
        "etherd/e10.10p10              0              0               0              7\n"
        "sdb                           0              0               0              0\n");
}

TEST(SystemReportTest, NamesUnreadableParts) {
    const auto report = unreadableReport();
    for (const bool asJson : {false, true}) {
        const auto printed = print(report, asJson);
        EXPECT_EQ(printed.exitCode, ExitStatus::error);
        EXPECT_EQ(printed.out, "");
        const std::string_view countersError = asJson ? "Error reading CPU time counters: Permission denied\n" : "";
        EXPECT_EQ(printed.err, std::format(
            "Error reading system information: Permission denied\n"
            "Error reading load average: Permission denied\n"
            "Error reading CPU usage: Permission denied\n"
            "Error reading per-CPU usage: Permission denied\n"
            "{}"
            "Error reading memory: Permission denied\n"
            "Error reading disk usage: Permission denied\n"
            "Error reading network interfaces: Permission denied\n"
            "Error reading network interface rates: Permission denied\n"
            "Error reading disk I/O stats: Permission denied\n"
            "Error reading disk I/O rates: Permission denied\n"
            "Error reading system activity: Permission denied\n"
            "Error reading system activity rates: Permission denied\n", countersError));
    }
}

TEST(SystemReportTest, LeavesOutWhatTheSystemDoesNotHave) {
    auto report = unreadableReport();
    report.perCpuUsage = PerCpuUsage{};
    constexpr SystemMemoryInfo withoutSwap{
        .totalKB = 5120, .freeKB = 4096, .availableKB = 3072, .buffersKB = 2048, .cachedKB = 1024,
    };
    report.memory = withoutSwap;
    report.disks.emplace();
    report.network.emplace();
    report.networkRates.emplace();
    report.diskIo.emplace();
    report.diskIoRates.emplace();
    const auto text = print(report, /*asJson=*/false);
    EXPECT_EQ(text.exitCode, ExitStatus::ok);
    EXPECT_EQ(text.out,
        "\n=== Memory (MiB) ===\n"
        "Total:              5\n"
        "Free:               4\n"
        "Available:          3 (usable by new programs)\n"
        "Buffers:            2\n"
        "Cached:             1\n");
    const auto json = print(report, /*asJson=*/true);
    EXPECT_EQ(json.exitCode, ExitStatus::ok);
    EXPECT_EQ(json.out,
        "{\n"
        R"(  "per_cpu": [],)" "\n"
        R"(  "memory_kb": {"total": 5120, "free": 4096, "available": 3072, "buffers": 2048, "cached": 1024, "swap_total": 0, "swap_free": 0},)" "\n"
        R"(  "disk_usage": [],)" "\n"
        R"(  "network_interfaces": [],)" "\n"
        R"(  "network_interface_rates": [],)" "\n"
        R"(  "disk_io_stats": [],)" "\n"
        R"(  "disk_io_rates": [])" "\n"
        "}\n");

    // Swap that is full is still there.
    report.memory->swapTotalKB = 2097152;
    EXPECT_TRUE(print(report, /*asJson=*/false).out.contains("Swap Total:         2048\nSwap Free:          0\n"));
}
