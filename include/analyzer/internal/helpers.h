// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "utils/types.h"
#include <filesystem>
#include <string>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace Internal {

std::error_code directoryError(const std::error_code& ec, utils::UtilsError missingError);
utils::Result<std::vector<std::pair<int, std::string>>> listNumericDirectories(
    const std::filesystem::path& path);
utils::Result<void> checkPidPathExistsAndPermissions(const std::filesystem::path& procPath, pid_t pid);

} // namespace Internal
