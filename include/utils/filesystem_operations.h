// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include "utils/types.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <functional>

namespace utils {

// Filesystem operations

Result<void> createDirectories(const std::filesystem::path& path);
Result<void> createSymlink(const std::filesystem::path& targetPath, const std::filesystem::path& linkPath);
Result<std::filesystem::path> readSymlink(const std::filesystem::path& linkPath);
// Removes a file, symbolic link, or directory. Symbolic links are removed
// directly without following or modifying their target. Rejects paths
// containing embedded NUL bytes with UtilsError::invalidArgument.
Result<void> remove(const std::filesystem::path& path, bool recursive = false);
// Creates a unique temporary file with mode 0600 inside the system temporary
// directory. Rejects a prefix or suffix containing '/' or an embedded NUL byte
// with UtilsError::invalidArgument.
Result<std::filesystem::path> createTemporaryFile(std::string_view prefix = "", std::string_view suffix = "");
// Creates a unique temporary directory with mode 0700 inside the system
// temporary directory. Rejects a prefix containing '/' or an embedded NUL byte
// with UtilsError::invalidArgument.
Result<std::filesystem::path> createTemporaryDirectory(std::string_view prefix = "");
Result<std::vector<std::filesystem::path>> listDirectory(const std::filesystem::path& path);
Result<void> copyFile(const std::filesystem::path& source, const std::filesystem::path& destination);



// Enum to control directory traversal flow
enum class TraversalControl : std::uint8_t {
    Continue, // NOLINT(readability-identifier-naming) -- 'continue' is a reserved keyword; continues traversal normally
    skipDir,     // When returned from a callback for a directory, the traversal will not recurse into that directory. It will continue with the next sibling.
    stop,        // Stop traversal immediately.
};

// Callback type for directory traversal
using TraversalCallback = std::function<TraversalControl(const std::filesystem::directory_entry& entry)>;

// Options for directory traversal
struct TraversalOptions {
    bool recursive = true;          // Traverse subdirectories
    bool followSymlinks = false;    // Follow symbolic links to directories
    bool includeDirectories = true; // Include directories in the callback
    bool includeFiles = true;       // Include files in the callback
    int maxDepth = -1;              // Maximum recursion depth (-1 for unlimited; values below -1 are invalid)
};

// Calls callback for every matching entry below dirPath. A link is handed over as
// a file unless followSymlinks is set and it leads to a folder. A folder that is
// already on the current path is handed over but not entered again.
// A stop from the callback is returned as UtilsError::traversalStopped.
Result<void> traverseDirectory(const std::filesystem::path& dirPath, TraversalCallback callback, const TraversalOptions& options = {});

// Moves or renames a file or symbolic link from source to destination, creating
// missing parent directories for destination. Across filesystems, regular files
// (preserving permissions and modification time) and symbolic links are staged
// under a hidden name in the destination directory and renamed into place so a
// failure leaves source and destination untouched; moving a directory across
// filesystems is refused. If only the final removal of source fails after
// destination has been replaced, returns that error and both copies exist.
// Rejects paths containing embedded NUL bytes with UtilsError::invalidArgument.
Result<void> moveFile(const std::filesystem::path& source, const std::filesystem::path& destination);



} // namespace utils
