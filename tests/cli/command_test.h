// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"
#include "utils/testing_framework.h"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <sstream>
#include <streambuf>
#include <string>
#include <utility>
#include <vector>

using namespace process_analyzer;

inline constexpr int parentPid = 100;
inline constexpr int workerPid = 200;
inline constexpr int absentPid = 2147483647; // Above the Linux PID limit even if a control command reaches the kernel.

class StopOnSecondMarkerBuf : public std::streambuf {
public:
    explicit StopOnSecondMarkerBuf(std::string markerText) : marker(std::move(markerText)) {}

    [[nodiscard]] const std::string& str() const { return buffer; }

protected:
    int_type overflow(int_type ch) override {
        if (failed) {
            return traits_type::eof();
        }
        if (traits_type::eq_int_type(ch, traits_type::eof())) {
            return traits_type::not_eof(ch);
        }
        buffer.push_back(traits_type::to_char_type(ch));
        if (countMarkers() >= 2) {
            failed = true;
            return traits_type::eof();
        }
        return ch;
    }

    std::streamsize xsputn(const char* s, std::streamsize count) override {
        std::streamsize written = 0;
        for (std::streamsize i = 0; i < count; ++i) {
            if (traits_type::eq_int_type(overflow(traits_type::to_int_type(s[i])), traits_type::eof())) {
                break;
            }
            ++written;
        }
        return written;
    }

private:
    [[nodiscard]] int countMarkers() const {
        int count = 0;
        std::size_t pos = 0;
        while ((pos = buffer.find(marker, pos)) != std::string::npos) {
            ++count;
            pos += marker.size();
        }
        return count;
    }

    std::string marker;
    std::string buffer;
    bool failed = false;
};

class ScopedCoutBuf {
public:
    explicit ScopedCoutBuf(std::streambuf* buf) : previous(std::cout.rdbuf(buf)) {}

    ~ScopedCoutBuf() { std::cout.rdbuf(previous); }

    ScopedCoutBuf(const ScopedCoutBuf&) = delete;
    ScopedCoutBuf& operator=(const ScopedCoutBuf&) = delete;
    ScopedCoutBuf(ScopedCoutBuf&&) = delete;
    ScopedCoutBuf& operator=(ScopedCoutBuf&&) = delete;

private:
    std::streambuf* previous;
};

class CliCommandsTest : public testing::Test {
protected:
    MockProc mockProc{"cli_commands"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
    ParsedArguments args;
    std::ostringstream out;
    std::ostringstream err;

    void SetUp() override {
        mockProc.buildProcess(parentPid).withName("parent")
            .withStatusField("VmRSS", "120 kB").withStatusField("VmSize", "1200 kB").create();
        mockProc.buildProcess(workerPid).withName("worker").withParent(parentPid)
            .withStatusField("VmRSS", "300 kB").withStatusField("VmSize", "3000 kB").create();

        args.command = "list";
        args.selectedColumns = {"pid", "name"};
        outputFormat.copyfmt(std::cout);
        originalOut = std::cout.rdbuf(out.rdbuf());
        originalErr = std::cerr.rdbuf(err.rdbuf());
    }

    void TearDown() override {
        std::cout.rdbuf(originalOut);
        std::cerr.rdbuf(originalErr);
        // A command leaves the number format of its caller as it was.
        EXPECT_EQ(std::cout.flags(), outputFormat.flags());
        EXPECT_EQ(std::cout.precision(), outputFormat.precision());
        std::cout.copyfmt(outputFormat);
    }

    void populateSystemTree(bool includeMeminfo = true) {
        constexpr double uptimeSeconds = 3661.0;
        constexpr double idleSeconds = 1200.0;
        constexpr unsigned long memTotalKb = 1048576;
        constexpr unsigned long memFreeKb = 524288;
        constexpr unsigned long memAvailableKb = 786432;
        constexpr unsigned long buffersKb = 32768;
        constexpr unsigned long cachedKb = 65536;
        constexpr unsigned long long rxBytes = 1024;
        constexpr unsigned long long rxPackets = 10;
        constexpr unsigned long long txBytes = 2048;
        constexpr unsigned long long txPackets = 20;

        mockProc.createUptime(uptimeSeconds, idleSeconds);
        mockProc.createVersion("Linux version 6.0.0-test");
        mockProc.createFileAt("etc/os-release", "NAME=Test\n");
        mockProc.createFileAt("sys/kernel/hostname", "test-host\n");
        mockProc.createFileAt("loadavg", "17.42 0.04 1.25 1/2 200\n");
        const MockProc::SystemStatData cpuStat{
            .user = 100,
            .nice = 0,
            .system = 50,
            .idle = 850,
            .ctxt = 5000,
            .btime = 1700000000,
            .processes = 42,
        };
        mockProc.createSystemStat({cpuStat, cpuStat});
        if (includeMeminfo) {
            const MockProc::MeminfoData meminfo{
                .memTotalKb = memTotalKb,
                .memFreeKb = memFreeKb,
                .memAvailableKb = memAvailableKb,
                .buffersKb = buffersKb,
                .cachedKb = cachedKb,
                .swapTotalKb = 0,
                .swapFreeKb = 0,
            };
            mockProc.createMeminfo(meminfo);
        }
        mockProc.createFileAt("mounts", "");
        const MockProc::NetDevStats netDev{
            .interface = "eth0",
            .rx_bytes = rxBytes,
            .rx_packets = rxPackets,
            .tx_bytes = txBytes,
            .tx_packets = txPackets,
        };
        mockProc.createNetDev({netDev});
        mockProc.createFileAt("diskstats", "   8       0 sda 10 0 20 1 30 0 40 2 0 3 3\n");
    }

    void expectSuccess(ProcessAnalyzer& target) {
        EXPECT_EQ(runCommand(args, target), ExitStatus::ok);
        EXPECT_TRUE(err.str().empty()) << err.str();
    }

    void expectSuccess() { expectSuccess(analyzer); }

private:
    std::ios outputFormat{nullptr};
    std::streambuf* originalOut = nullptr;
    std::streambuf* originalErr = nullptr;
};

inline auto parseCommand(std::vector<std::string> words, const char* program = "processAnalyzer") {
    if (program) words.insert(words.begin(), program);
    std::vector<char*> argv(words.size());
    std::ranges::transform(words, argv.begin(), [](std::string& word) { return word.data(); });
    return parseCommandLine(static_cast<int>(argv.size()), argv);
}

inline std::string commandOutput(const fs::path& procPath, const ParsedArguments& args) {
    ProcessAnalyzer analyzer(procPath);
    std::ostringstream out;
    const ScopedCoutBuf redirect(out.rdbuf());
    EXPECT_EQ(runCommand(args, analyzer), ExitStatus::ok);
    return out.str();
}
