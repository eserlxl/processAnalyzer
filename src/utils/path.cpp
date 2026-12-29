// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/path.h"

namespace utils {

bool hasEmbeddedNul(const std::filesystem::path& path) {
    return path.native().contains(static_cast<std::filesystem::path::value_type>('\0'));
}

} // namespace utils
