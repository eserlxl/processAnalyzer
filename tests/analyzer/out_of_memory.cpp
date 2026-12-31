// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "utils/testing_framework.h"

#include <cstddef>
#include <cstdlib>
#include <new>

using namespace process_analyzer;

namespace {
// How many more allocations of this thread succeed before one fails. Negative when none is to fail.
thread_local int allocationsLeft = -1;
thread_local bool refused = false;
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
    constexpr int pid = 100;
    MockProc mockProc("mock_proc_out_of_memory");
    mockProc.buildProcess(pid).withName("server").withFd(3, "socket:[10001]").withFd(4, "/tmp/log").create();
    mockProc.addThread(pid, pid + 1, {});
    mockProc.createSocketTable(pid, "tcp",
        "header\n0: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 10001\n");
    const ProcessAnalyzer analyzer(mockProc.getPath());
    ProcessFilter filter;
    filter.openFileContains = "log";

    const auto check = [](const char* function, const auto& read) {
        SCOPED_TRACE(function);
        EXPECT_TRUE(read().has_value()); // Later calls reuse what the first one has set up.
        // The first allocation fails, then the second, until a call needs no more.
        int failing = -1;
        do {
            refused = false;
            allocationsLeft = ++failing;
            try {
                (void)read();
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
}
