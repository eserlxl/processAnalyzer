// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/path.h"

namespace process_analyzer::utils {

bool hasEmbeddedNul(const std::filesystem::path& path) {
    return path.native().contains(static_cast<std::filesystem::path::value_type>('\0'));
}

} // namespace process_analyzer::utils
