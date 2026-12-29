// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "utils/types.h"
#include <cstddef>
#include <filesystem>
#include <string>

namespace process_analyzer::utils {

// File I/O
/**
 * @brief Reads the entire content of a text file into a string.
 * @param path The path to the file.
 * @return A Result containing the file content as a string, or an error.
 * @note Assumes the file is encoded in UTF-8.
 */
Result<std::string> readTextFile(const std::filesystem::path& path);
// Stops after `limit` bytes.
Result<std::string> readTextFileAt(int directoryFd, const std::filesystem::path& name,
                                   std::size_t limit = std::string::npos);

} // namespace process_analyzer::utils
