// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_SYSTEM_H
#define UTILS_SYSTEM_H

#include "utils/types.h"
#include <string>
#include <string_view>
#include <filesystem>

namespace utils {

// System Interaction
struct CommandOutput {
    std::string stdoutStr;
    std::string stderrStr;
    int exitCode;
};
// Runs the text through /bin/sh -c, so text from outside must be escaped by the
// caller or it can run any command. The exit code is 128 + N after signal N.
// If the status is no longer available (ECHILD), the captured output is
// returned with exitCode set to -1.
Result<CommandOutput> executeCommand(std::string_view command);



Result<std::string> getEnv(std::string_view name);
Result<void> setEnv(std::string_view name, std::string_view value);
Result<void> unsetEnv(std::string_view name);
Result<std::filesystem::path> getCurrentWorkingDirectory();
Result<void> setCurrentWorkingDirectory(const std::filesystem::path& path);

} // namespace utils

#endif // UTILS_SYSTEM_H
