// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/filesystem_attributes.h"
#include "utils/path.h"

#include <cerrno>
#include <fcntl.h>
#include <system_error>
#include <unistd.h>
#include <vector>

#ifdef __linux__
#include <grp.h>
#include <pwd.h>
#include <sys/types.h>
#endif

namespace utils {

Result<uintmax_t> getFileSize(const std::filesystem::path& filePath) {
    if (hasEmbeddedNul(filePath)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    auto size = std::filesystem::file_size(filePath, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return size;
}

Result<bool> exists(const std::filesystem::path& path) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    bool result = std::filesystem::exists(path, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return result;
}

namespace {
Result<bool> hasFileType(const std::filesystem::path& path, std::filesystem::file_type type) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    const auto status = type == std::filesystem::file_type::symlink
        ? std::filesystem::symlink_status(path, ec) : std::filesystem::status(path, ec);
    if (ec && status.type() != std::filesystem::file_type::not_found) {
        return std::unexpected(ec);
    }
    return status.type() == type;
}

Result<void> changePermissions(const std::filesystem::path& path, std::filesystem::perms prms,
                               std::filesystem::perm_options options) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    std::filesystem::permissions(path, prms, options, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return {};
}
} // namespace

Result<bool> isFile(const std::filesystem::path& path) {
    return hasFileType(path, std::filesystem::file_type::regular);
}

Result<bool> isDirectory(const std::filesystem::path& path) {
    return hasFileType(path, std::filesystem::file_type::directory);
}

Result<bool> isSymlink(const std::filesystem::path& path) {
    return hasFileType(path, std::filesystem::file_type::symlink);
}

// Note: This function returns POSIX-style permissions. On non-POSIX systems like Windows,
// this may not fully represent the file's permissions, as they use ACLs.
Result<std::filesystem::perms> getPermissions(const std::filesystem::path& path) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    auto status = std::filesystem::status(path, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return status.permissions();
}

Result<void> setPermissions(const std::filesystem::path& path, std::filesystem::perms prms) {
    return changePermissions(path, prms, std::filesystem::perm_options::replace);
}

Result<void> addPermissions(const std::filesystem::path& path, std::filesystem::perms prms) {
    return changePermissions(path, prms, std::filesystem::perm_options::add);
}

Result<void> removePermissions(const std::filesystem::path& path, std::filesystem::perms prms) {
    return changePermissions(path, prms, std::filesystem::perm_options::remove);
}

#ifdef __linux__
namespace {
// Finds the number of a user or group name with getpwnam_r or getgrnam_r.
template <typename Entry, typename Id>
Result<Id> lookupId(int (*lookup)(const char*, Entry*, char*, size_t, Entry**), Id Entry::*id, const std::string& name) {
    constexpr size_t initialBufferSize = 1024;
    std::vector<char> buffer(initialBufferSize);
    Entry entry{};
    Entry* found = nullptr;
    int err = 0;
    while ((err = lookup(name.c_str(), &entry, buffer.data(), buffer.size(), &found)) == ERANGE) {
        buffer.resize(buffer.size() * 2);
    }
    if (err != 0) {
        return std::unexpected(std::error_code(err, std::generic_category()));
    }
    if (found == nullptr) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    return entry.*id;
}
} // namespace

Result<void> chown(const std::filesystem::path& path, const std::string& owner, const std::string& group) {
    if (hasEmbeddedNul(path) || owner.contains('\0') || group.contains('\0')) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    uid_t uid = -1;
    gid_t gid = -1;

    if (!owner.empty()) {
        auto result = lookupId(::getpwnam_r, &passwd::pw_uid, owner);
        if (!result) {
            return std::unexpected(result.error());
        }
        uid = *result;
    }

    if (!group.empty()) {
        auto result = lookupId(::getgrnam_r, &::group::gr_gid, group);
        if (!result) {
            return std::unexpected(result.error());
        }
        gid = *result;
    }

    if (::chown(path.c_str(), uid, gid) != 0) {
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }

    return {};
}
#else
Result<void> chown(const std::filesystem::path& path, const std::string& owner, const std::string& group) {
    (void)path;
    (void)owner;
    (void)group;
    // Changing file ownership (chown) is a platform-specific and complex operation,
    // often requiring elevated privileges. It is not currently supported by this utility
    // to maintain cross-platform compatibility and simplicity.
    return std::unexpected(make_error_code(UtilsError::unsupportedOperation));
}
#endif

namespace {
// Asks the kernel, which also knows groups, access lists and read-only filesystems.
Result<bool> mayAccess(const std::filesystem::path& path, int mode) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    if (::faccessat(AT_FDCWD, path.c_str(), mode, AT_EACCESS) == 0) {
        return true;
    }
    // Writing: EPERM for an immutable file, EROFS for a read-only filesystem, ETXTBSY for a running program.
    const int err = errno;
    if (err == EACCES || err == EPERM || err == EROFS || err == ETXTBSY) {
        return false;
    }
    return std::unexpected(std::error_code(err, std::generic_category()));
}
} // namespace

Result<bool> isReadable(const std::filesystem::path& path) {
    return mayAccess(path, R_OK);
}

Result<bool> isWritable(const std::filesystem::path& path) {
    return mayAccess(path, W_OK);
}

Result<bool> isExecutable(const std::filesystem::path& path) {
    return mayAccess(path, X_OK);
}

} // namespace utils
