// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/path.h"

namespace utils {

Result<std::filesystem::path> canonicalPath(const std::filesystem::path& path) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    auto canonical = std::filesystem::canonical(path, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return canonical;
}

Result<std::filesystem::path> makeRelative(const std::filesystem::path& path, const std::filesystem::path& base) {
    // An empty path, such as the parent of a bare file name, stands for the current directory.
    auto absolutePath = getAbsolutePath(path.empty() ? "." : path);
    if (!absolutePath) {
        return absolutePath;
    }
    auto absoluteBase = getAbsolutePath(base.empty() ? "." : base);
    if (!absoluteBase) {
        return absoluteBase;
    }
    std::error_code ec;
    auto relativePath = std::filesystem::relative(*absolutePath, *absoluteBase, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return relativePath;
}

Result<bool> pathsEquivalent(const std::filesystem::path& p1, const std::filesystem::path& p2) {
    if (hasEmbeddedNul(p1) || hasEmbeddedNul(p2)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    bool equivalent = std::filesystem::equivalent(p1, p2, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return equivalent;
}



// Simple utility wrappers for common path operations
Result<std::filesystem::path> getAbsolutePath(const std::filesystem::path& path) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    auto absolutePath = std::filesystem::absolute(path, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return absolutePath;
}

std::string getFileName(const std::filesystem::path& path) {
    return path.filename().string();
}

std::string getFileNameWithoutExtension(const std::filesystem::path& path) {
    return path.stem().string();
}

std::string getFileExtension(const std::filesystem::path& path) {
    return path.extension().string();
}

std::filesystem::path getParentPath(const std::filesystem::path& path) {
    return path.parent_path();
}

std::filesystem::path joinPaths(const std::vector<std::filesystem::path>& paths) {
    std::filesystem::path result;
    for (const auto& p : paths) {
        // If `p` is an absolute path, operator/= replaces the existing `result`.
        result /= p;
    }
    return result;
}

bool hasEmbeddedNul(const std::filesystem::path& path) {
    return path.native().contains(static_cast<std::filesystem::path::value_type>('\0'));
}

} // namespace utils
