// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/command_test.h"
#include "utils/testing_framework.h"
#include "utils/time.h"

#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <iostream>
#include <new>
#include <streambuf>
#include <string>
#include <vector>

using namespace process_analyzer;

namespace {
// How many more allocations of this thread succeed before one fails. Negative when none is to fail.
thread_local int allocationsLeft = -1;
thread_local bool refused = false;

// Takes all output and needs no memory for it.
struct Sink : std::streambuf {
    int_type overflow(int_type letter) override { return traits_type::not_eof(letter); }
};
} // namespace

// These replace the ones of the whole test program, also for the standard library. Inlined, one half of a pair would
// make GCC warn of the other half.
[[gnu::noinline]] void* operator new(std::size_t size) {
    if (allocationsLeft >= 0) {
        --allocationsLeft;
        refused = allocationsLeft < 0;
        if (refused) throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size)) return memory;
    throw std::bad_alloc();
}
[[gnu::noinline]] void* operator new(std::size_t size, const std::nothrow_t& /*tag*/) noexcept { return std::malloc(size); }
[[gnu::noinline]] void operator delete(void* memory) noexcept { std::free(memory); }
[[gnu::noinline]] void operator delete(void* memory, std::size_t /*size*/) noexcept {
    std::free(memory); // NOLINT(clang-analyzer-cplusplus.NewDelete) -- Clang 19 counts a delete expression as a release too
}

TEST(OutOfMemoryTest, LetsTheExceptionThrough) {
    using namespace std::chrono_literals;
    constexpr int pid = 100;
    MockProc mockProc("mock_proc_out_of_memory");
    mockProc.buildProcess(pid).withName("server").withFd(3, "socket:[10001]").withFd(4, "/tmp/log")
        .withStatusField("Cpus_allowed_list", "0-3")
        .withMap({.addressRange = "7f0000000000-7f0000001000", .perms = "r-xp", .pathname = "/usr/bin/server"})
        .create();
    mockProc.addThread(pid, pid + 1, {});
    mockProc.createSocketTable(pid, "tcp",
        "header\n0: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    mockProc.createProcFile(pid, "limits", std::format("{:<26}{:<21}{:<21}{}\n{:<26}{:<21}{:<21}{}\n",
        "Limit", "Soft Limit", "Hard Limit", "Units", "Max open files", 1024, 4096, "files"));
    mockProc.createProcFile(pid, "cgroup", "0::/system.slice/server.service\n");
    mockProc.createSystemStat(std::vector<MockProc::SystemStatData>(2));
    mockProc.createMeminfo({.memTotalKb = 16000000});
    mockProc.createUptime(1000, 1000);
    mockProc.createVersion("Linux version 7.0.0 (mock)");
    mockProc.createFileAt("etc/os-release", "NAME=\"Mock Distribution\"\n");
    mockProc.createFileAt("mounts", "/dev/sda1 " + mockProc.getPath() + " ext4 rw 0 0\n");
    ProcessAnalyzer analyzer(mockProc.getPath());
    ProcessFilter filter;
    filter.openFileContains = "log";

    const auto check = [](const char* function, const auto& read) {
        SCOPED_TRACE(function);
        std::fputs((std::string(function) + "\n").c_str(), stderr); // The last one ended the program, if that happens.
        EXPECT_TRUE(read().has_value()); // Later calls reuse what the first one has set up.
        // The first allocation fails, then the second, until a call needs no more.
        int failing = -1;
        do {
            refused = false;
            allocationsLeft = ++failing;
            try {
                (void)read();
                ASSERT_FALSE(refused) << "Allocation " << failing + 1 << " failed, and the call gave an answer";
            } catch (const std::bad_alloc&) {
                continue;
            }
        } while (refused);
        allocationsLeft = -1;
        EXPECT_GT(failing, 0);
    };
    check("getPids", [&] { return analyzer.getPids(); });
    check("getProcessThreads", [&] { return analyzer.getProcessThreads(pid); });
    check("getProcessOpenFileDetails", [&] { return analyzer.getProcessOpenFileDetails(pid); });
    check("getNetworkConnections", [&] { return analyzer.getNetworkConnections(pid); });
    check("queryProcesses", [&] { return analyzer.queryProcesses(filter); });
    check("getProcessMemoryMaps", [&] { return analyzer.getProcessMemoryMaps(pid); });
    check("getProcessResourceLimits", [&] { return analyzer.getProcessResourceLimits(pid); });
    check("getProcessCgroupInfo", [&] { return analyzer.getProcessCgroupInfo(pid); });
    check("getProcessCpuAffinity", [&] { return analyzer.getProcessCpuAffinity(pid); });
    check("getSystemInfo", [&] { return analyzer.getSystemInfo(); });
    check("getSystemMemoryInfo", [&] { return analyzer.getSystemMemoryInfo(); });
    check("getSystemCpuStats", [&] { return analyzer.getSystemCpuStats(); });
    check("getPerCpuUsage", [&] { return analyzer.getPerCpuUsage(0ms); });
    check("getSystemActivityStats", [&] { return analyzer.getSystemActivityStats(); });
    check("getSystemDiskUsage", [&] { return analyzer.getSystemDiskUsage(); });

    Sink sink;
    auto* const output = std::cout.rdbuf(&sink);
    auto* const errors = std::cerr.rdbuf(&sink);
    check("printSystemReport", [] { return utils::Result<int>(printSystemReport({}, true)); });
    const auto search = parseCommand({"summary", "--name", "longer than 15 bytes"});
    check("summary", [&] { return utils::Result<int>(runCommand(*search, analyzer)); });
#ifdef __GLIBC__ // With musl, std::put_time() itself ends the program, and `show` calls it for the start time.
    check("formatTimestamp", [] { return utils::formatTimestamp(0); });
    const auto maps = parseCommand({"show", "100", "--maps"});
    check("show --maps", [&] { return utils::Result<int>(runCommand(*maps, analyzer)); });
#endif
    std::cout.rdbuf(output);
    std::cerr.rdbuf(errors);
}
