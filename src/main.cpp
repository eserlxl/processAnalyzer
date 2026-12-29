// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <exception>
#include <filesystem>
#include <iostream>
#include <span>

#include "analyzer/core.h"
#include "cli/args.h"
#include "cli/commands.h"

int main(int argc, char* argv[]) {
    using namespace process_analyzer;
    try {
        auto argsOpt = parseCommandLine(argc, std::span(argv, argc));
        if (!argsOpt) {
            return ExitStatus::usage;
        }

        ProcessAnalyzer analyzer(std::filesystem::path("/proc"));
        return runCommand(*argsOpt, analyzer);
    } catch (const std::exception& e) {
        std::cerr << "Unhandled exception: " << e.what() << "\n";
        return ExitStatus::error;
    }
}
