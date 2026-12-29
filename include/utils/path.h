// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_PATH_H
#define UTILS_PATH_H

#include <filesystem>

namespace utils {

bool hasEmbeddedNul(const std::filesystem::path& path);

} // namespace utils

#endif // UTILS_PATH_H
