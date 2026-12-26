// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/internal/helpers.h"
#include "utils/string.h"
#include <algorithm>
#include <filesystem>
#include <string>
#include <utility>

namespace fs = std::filesystem;

namespace Internal {

std::error_code directoryError(const std::error_code& ec, utils::UtilsError missingError) {
    if (ec == std::errc::no_such_file_or_directory) {
        return utils::make_error_code(missingError);
    }
    // A proc filesystem mounted with hidepid=1 answers EPERM.
    if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) {
        return utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    }
    return utils::make_error_code(utils::UtilsError::analyzerSystemError);
}

utils::Result<std::vector<std::pair<int, std::string>>> listNumericDirectories(const fs::path& path) {
    std::error_code ec;
    fs::directory_iterator it(path, ec);
    if (ec) return std::unexpected(directoryError(ec, utils::UtilsError::fileNotFound));

    std::vector<std::pair<int, std::string>> entries;
    for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
        auto name = it->path().filename().string();
        auto id = utils::parseInteger<int>(name);
        if (!id || *id <= 0) continue;

        std::error_code statusEc;
        if (it->is_directory(statusEc)) {
            entries.emplace_back(*id, std::move(name));
        } else if (statusEc && statusEc != std::errc::no_such_file_or_directory) {
            return std::unexpected(directoryError(statusEc, utils::UtilsError::fileNotFound));
        }
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return std::unexpected(directoryError(ec, utils::UtilsError::fileNotFound));
    }
    std::ranges::sort(entries, {}, &std::pair<int, std::string>::first);
    return entries;
}

utils::Result<void> checkPidPathExistsAndPermissions(const fs::path& procPath, pid_t pid) {
    std::error_code ec;
    fs::directory_iterator testIter(procPath / std::to_string(pid), ec);
    if (ec) {
        return std::unexpected(directoryError(ec, utils::UtilsError::analyzerProcessNotFound));
    }
    return {};
}

} // namespace Internal
