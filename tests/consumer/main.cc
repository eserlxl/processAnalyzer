// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/types.h" // the header of the application
#include "analyzer/core.h"

static_assert(requires(process_analyzer::NetworkConnection connection) {
    process_analyzer::ProcessInfo{};
    process_analyzer::SystemInfo{};
    connection.socketType = process_analyzer::SocketType::tcp;
    connection.addressFamily = process_analyzer::AddressFamily::iPv6;
});

struct Monitor {
    process_analyzer::ProcessAnalyzer analyzer;
    int seconds = 1;
};

int main() {
    [[maybe_unused]] const OwnType own;
    const process_analyzer::ProcessAnalyzer analyzer("proc");
    const Monitor monitor{.analyzer = {}, .seconds = 2}; // fails to compile if the constructor is explicit
    // A member that came after 1.0.0 needs a default value, or this gives a warning.
    [[maybe_unused]] const process_analyzer::OpenFileDescriptorInfo file{.path = "/tmp/file"};
    return analyzer.getProcPath() == "proc" && monitor.analyzer.getProcPath() == "/proc" ? 0 : 1;
}
