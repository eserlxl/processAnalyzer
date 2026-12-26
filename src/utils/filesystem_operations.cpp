// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/filesystem_operations.h"
#include "utils/path.h"
#include "utils/scoped_fd.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <vector>
#include <random>
#include <fcntl.h> // For open, O_CREAT etc.
#include <system_error>

#ifdef __linux__
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <pwd.h>
#include <grp.h>
#endif

// Fallback for non-linux
#ifndef __linux__
#include <io.h>
#define open _open
#define close _close
#define O_CREAT _O_CREAT
#define O_EXCL _O_EXCL
#define O_WRONLY _O_WRONLY
#endif

namespace utils {

namespace {
constexpr size_t tempFileSuffixLen = 6;
constexpr size_t tempCreationRetries = 10;
constexpr size_t randomNameLen = 16;
constexpr size_t copyBufferSize = 8192;

std::string generateRandomString(size_t length) {
  static constexpr std::string_view charset = "0123456789"
                                                "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
                                                "abcdefghijklmnopqrstuvwxyz";
  thread_local std::mt19937 rg{std::random_device{}()};
  thread_local std::uniform_int_distribution<std::string::size_type> pick(
      0, charset.size() - 1);

  std::string s;
  s.reserve(length);
  for (size_t i = 0; i < length; ++i)
    s += charset[pick(rg)];
  return s;
}

#ifdef __linux__
constexpr mode_t stagedFileMode = 0600;
// The copy can belong to another user, so set-user-ID and set-group-ID are dropped.
constexpr mode_t preservedModeMask = 0777;

class StagedPathGuard {
public:
  explicit StagedPathGuard(std::filesystem::path path) noexcept
      : stagedPath(std::move(path)) {}
  ~StagedPathGuard() {
    if (!stagedPath.empty()) {
      ::unlink(stagedPath.c_str());
    }
  }
  StagedPathGuard(const StagedPathGuard&) = delete;
  StagedPathGuard& operator=(const StagedPathGuard&) = delete;
  StagedPathGuard(StagedPathGuard&&) = delete;
  StagedPathGuard& operator=(StagedPathGuard&&) = delete;

  void release() noexcept { stagedPath.clear(); }

private:
  std::filesystem::path stagedPath;
};

std::filesystem::path makeStagedPath(const std::filesystem::path& destDir) {
  static constexpr std::string_view stagedPrefix = ".moveFile.";
  static constexpr std::string_view stagedSuffix = ".tmp";
  std::string name;
  name.reserve(stagedPrefix.size() + randomNameLen + stagedSuffix.size());
  name.append(stagedPrefix);
  name.append(generateRandomString(randomNameLen));
  name.append(stagedSuffix);
  return destDir / name;
}

Result<std::filesystem::path>
stageRegularFile(const std::filesystem::path& source,
                 const std::filesystem::path& destDir) {
  int rawSrcFd = -1;
  do {
    rawSrcFd = ::open(source.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  } while (rawSrcFd < 0 && errno == EINTR);
  if (rawSrcFd < 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  ScopedFd srcFd(rawSrcFd);

  struct stat srcStat {};
  if (::fstat(srcFd.get(), &srcStat) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  if (!S_ISREG(srcStat.st_mode)) {
    return std::unexpected(make_error_code(UtilsError::invalidArgument));
  }

  std::filesystem::path stagedPath;
  int rawDstFd = -1;
  for (size_t i = 0; i < tempCreationRetries; ++i) {
    stagedPath = makeStagedPath(destDir);
    do {
      rawDstFd = ::open(stagedPath.c_str(),
                        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                        stagedFileMode);
    } while (rawDstFd < 0 && errno == EINTR);
    if (rawDstFd >= 0) {
      break;
    }
    if (errno == EEXIST) {
      continue;
    }
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  if (rawDstFd < 0) {
    return std::unexpected(make_error_code(UtilsError::ioError));
  }

  StagedPathGuard guard(stagedPath);
  ScopedFd dstFd(rawDstFd);

  std::array<char, copyBufferSize> buffer{};
  while (true) {
    const ssize_t bytesRead = ::read(srcFd.get(), buffer.data(), buffer.size());
    if (bytesRead < 0) {
      if (errno == EINTR) {
        continue;
      }
      return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    if (bytesRead == 0) {
      break;
    }

    size_t written = 0;
    const auto totalToWrite = static_cast<size_t>(bytesRead);
    while (written < totalToWrite) {
      const ssize_t bytesWritten =
          ::write(dstFd.get(), buffer.data() + written, totalToWrite - written);
      if (bytesWritten < 0) {
        if (errno == EINTR) {
          continue;
        }
        return std::unexpected(std::error_code(errno, std::generic_category()));
      }
      if (bytesWritten == 0) {
        return std::unexpected(make_error_code(UtilsError::ioError));
      }
      written += static_cast<size_t>(bytesWritten);
    }
  }

  if (::fchmod(dstFd.get(), srcStat.st_mode & preservedModeMask) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }

  // Copy timestamps after writes finish so write() does not overwrite mtime.
  const std::array<timespec, 2> times = {srcStat.st_atim, srcStat.st_mtim};
  if (::futimens(dstFd.get(), times.data()) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }

  int syncRes = 0;
  do {
    syncRes = ::fsync(dstFd.get());
  } while (syncRes != 0 && errno == EINTR);
  if (syncRes != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }

  if (dstFd.close() != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }

  guard.release();
  return stagedPath;
}

Result<std::filesystem::path>
stageSymlink(const std::filesystem::path& source,
             const std::filesystem::path& destDir) {
  std::error_code ec;
  const auto linkTarget = std::filesystem::read_symlink(source, ec);
  if (ec) {
    return std::unexpected(ec);
  }

  for (size_t i = 0; i < tempCreationRetries; ++i) {
    auto stagedPath = makeStagedPath(destDir);
    if (::symlink(linkTarget.c_str(), stagedPath.c_str()) == 0) {
      return stagedPath;
    }
    if (errno == EEXIST) {
      continue;
    }
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  return std::unexpected(make_error_code(UtilsError::ioError));
}
#endif

Result<void> checkIsDirectory(const std::filesystem::path& path) {
  std::error_code ec;
  const auto type = std::filesystem::status(path, ec).type();
  if (type == std::filesystem::file_type::not_found) {
    return std::unexpected(make_error_code(UtilsError::fileNotFound));
  }
  if (ec) {
    return std::unexpected(ec);
  }
  if (type != std::filesystem::file_type::directory) {
    return std::unexpected(make_error_code(UtilsError::notADirectory));
  }
  return {};
}

// Names a folder whatever path leads to it.
using DirectoryId = std::pair<dev_t, ino_t>;

// ancestors holds the folders on the current path, and only while links are
// followed. It is passed by value because each level adds its own folder.
Result<void> walkDirectory(const std::filesystem::path& dir, int depth,
                           TraversalCallback& callback,
                           const TraversalOptions& options,
                           std::vector<DirectoryId> ancestors) {
  if (options.followSymlinks) {
    struct stat st {};
    if (::stat(dir.c_str(), &st) != 0) {
      return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    const DirectoryId id{st.st_dev, st.st_ino};
    if (std::ranges::contains(ancestors, id)) {
      return {};
    }
    ancestors.push_back(id);
  }

  std::error_code ec;
  std::filesystem::directory_iterator it(dir, ec);
  for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
    const auto& entry = *it;

    // These two use the type from the listing, so most entries need no stat.
    std::error_code typeEc;
    const bool isLink = entry.is_symlink(typeEc);
    const bool isDir = !typeEc && (!isLink || options.followSymlinks) &&
                       entry.is_directory(typeEc);
    const bool isMissing = typeEc == std::errc::no_such_file_or_directory ||
                           typeEc == std::errc::not_a_directory;
    if (isMissing && !isLink) {
      continue; // Removed since the folder was listed.
    }
    // A link that leads nowhere is handed over as a file.
    if (typeEc && !isMissing &&
        typeEc != std::errc::too_many_symbolic_link_levels) {
      return std::unexpected(typeEc);
    }

    auto control = TraversalControl::Continue;
    if (isDir ? options.includeDirectories : options.includeFiles) {
      control = callback(entry);
    }
    if (control == TraversalControl::stop) {
      return std::unexpected(make_error_code(UtilsError::traversalStopped));
    }
    if (!isDir || !options.recursive || control == TraversalControl::skipDir ||
        depth == options.maxDepth) {
      continue;
    }

    const auto walked =
        walkDirectory(entry.path(), depth + 1, callback, options, ancestors);
    // A folder that was removed during the walk is no error.
    if (!walked && walked.error() != std::errc::no_such_file_or_directory) {
      return walked;
    }
  }
  if (ec) {
    return std::unexpected(ec);
  }
  return {};
}
}

Result<void> traverseDirectory(const std::filesystem::path& dirPath, TraversalCallback callback, const TraversalOptions& options) {
    if (!callback || options.maxDepth < -1) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    if (auto root = checkIsDirectory(dirPath); !root) {
        return root;
    }
    return walkDirectory(dirPath, 0, callback, options, {});
}

Result<void> createDirectories(const std::filesystem::path& path) {
    std::error_code ec;
    std::filesystem::create_directories(path, ec);

    if (!ec) {
        return {}; // Success
    }

    // If create_directories fails, check the specific error.
    // If the path already exists and is a directory, consider it a success.
    // This check is important because `create_directories` might fail with file_exists
    // if an intermediate path component is a file, or if the target path itself is a file.
    std::error_code statusEc;
    if (std::filesystem::exists(path, statusEc)) {
        if (std::filesystem::is_directory(path, statusEc)) {
            // Target path exists and is a directory. Operation successful.
            return {};
        }             // Target path exists but is not a directory (it's a file).
            // Return fileAlreadyExists error.
            return std::unexpected(make_error_code(UtilsError::fileAlreadyExists));
       
    }

    // If the target path does not exist, but `create_directories` failed,
    // the error must be due to an intermediate path component.
    if (ec == std::make_error_code(std::errc::permission_denied)) {
        return std::unexpected(make_error_code(UtilsError::permissionDenied));
    }
    
    if (ec == std::make_error_code(std::errc::not_a_directory)) {
        // This error usually means an intermediate component is a file.
        return std::unexpected(make_error_code(UtilsError::notADirectory));
    }
    
    // For any other filesystem error during directory creation.
    return std::unexpected(ec);
}

Result<void> remove(const std::filesystem::path& path, bool recursive) {
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    std::error_code ec;
    const auto status = std::filesystem::symlink_status(path, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
        return std::unexpected(make_error_code(UtilsError::fileNotFound));
    }
    if (ec) {
        if (ec == std::make_error_code(std::errc::permission_denied)) {
            return std::unexpected(make_error_code(UtilsError::permissionDenied));
        }
        return std::unexpected(ec);
    }

    // Only recurse into real directories; symlinks are always unlinked directly.
    bool removed = false;
    if (recursive && status.type() == std::filesystem::file_type::directory) {
        removed = std::filesystem::remove_all(path, ec) > 0;
    } else {
        removed = std::filesystem::remove(path, ec);
    }

    if (ec) {
        if (ec == std::make_error_code(std::errc::permission_denied)) {
            return std::unexpected(make_error_code(UtilsError::permissionDenied));
        }
        return std::unexpected(ec);
    }
    if (!removed) {
        return std::unexpected(make_error_code(UtilsError::fileNotFound));
    }
    return {};
}

Result<std::vector<std::filesystem::path>> listDirectory(const std::filesystem::path& path) {
    if (auto root = checkIsDirectory(path); !root) {
        return std::unexpected(root.error());
    }

    std::vector<std::filesystem::path> entries;
    std::error_code ec;
    std::filesystem::directory_iterator it(path, ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        entries.push_back(it->path());
    }
    if (ec) {
        return std::unexpected(ec);
    }
    return entries;
}

Result<void> copyFile(const std::filesystem::path& source, const std::filesystem::path& destination) {
    std::error_code ec;
    const bool regularSource = std::filesystem::is_regular_file(source, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    if (!regularSource) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    auto parentPath = destination.parent_path();
    if (!parentPath.empty()) {
        auto createDirResult = createDirectories(parentPath);
        if (!createDirResult) {
            return createDirResult; // Propagate error from createDirectories
        }
    }
    std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return {};
}

Result<void> moveFile(const std::filesystem::path& source, const std::filesystem::path& destination) {
    if (hasEmbeddedNul(source) || hasEmbeddedNul(destination)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    auto parentPath = destination.parent_path();
    if (!parentPath.empty()) {
        auto createDirResult = createDirectories(parentPath);
        if (!createDirResult) {
            return createDirResult;
        }
    }

    std::error_code ec;
    std::filesystem::rename(source, destination, ec);
    if (!ec) {
        return {};
    }

    if (ec != std::make_error_code(std::errc::cross_device_link)) {
        return std::unexpected(ec);
    }

#ifdef __linux__
    struct stat sourceStat {};
    if (::lstat(source.c_str(), &sourceStat) != 0) {
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }

    const std::filesystem::path destDir =
        parentPath.empty() ? std::filesystem::path(".") : parentPath;

    Result<std::filesystem::path> stagedResult =
        std::unexpected(make_error_code(UtilsError::invalidArgument));
    if (S_ISREG(sourceStat.st_mode)) {
        stagedResult = stageRegularFile(source, destDir);
    } else if (S_ISLNK(sourceStat.st_mode)) {
        stagedResult = stageSymlink(source, destDir);
    } else {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    if (!stagedResult) {
        return std::unexpected(stagedResult.error());
    }

    StagedPathGuard stagedGuard(*stagedResult);
    if (::rename(stagedResult->c_str(), destination.c_str()) != 0) {
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    stagedGuard.release();

    if (::unlink(source.c_str()) != 0) {
        return std::unexpected(std::error_code(errno, std::generic_category()));
    }
    return {};
#else
    return std::unexpected(ec);
#endif
}

Result<void> createSymlink(const std::filesystem::path& targetPath, const std::filesystem::path& linkPath) {
    std::error_code ec;
    // Create parent directories for the symlink if they don't exist
    auto parentPath = linkPath.parent_path();
    if (!parentPath.empty()) {
        auto createDirResult = createDirectories(parentPath);
        if (!createDirResult) {
            return createDirResult; // Propagate error from createDirectories
        }
    }

    std::filesystem::create_symlink(targetPath, linkPath, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return {};
}

Result<std::filesystem::path> readSymlink(const std::filesystem::path& linkPath) {
    std::error_code ec;
    if (!std::filesystem::is_symlink(linkPath, ec)) {
        if (ec) return std::unexpected(ec);
        return std::unexpected(make_error_code(UtilsError::invalidArgument)); // Not a symlink
    }
    std::filesystem::path target = std::filesystem::read_symlink(linkPath, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return target;
}



Result<std::filesystem::path>
createTemporaryFile(std::string_view prefix, std::string_view suffix) {
  std::error_code ec;
  auto tempDir = std::filesystem::temp_directory_path(ec);
  if (ec) {
    return std::unexpected(ec); // Error getting temp path itself
  }
  if (!std::filesystem::exists(tempDir, ec) ||
      !std::filesystem::is_directory(tempDir, ec)) {
    if (ec)
      return std::unexpected(ec); // Error checking existence or type
    return std::unexpected(make_error_code(UtilsError::tempDirectoryError));
  }
  std::filesystem::path tempPath;

  // Try a few times to generate a unique name and create atomically.
  for (size_t i = 0; i < tempCreationRetries; ++i) {
    std::string name;
    name.reserve(prefix.size() + randomNameLen + suffix.size());
    name.append(prefix);
    name.append(generateRandomString(randomNameLen));
    name.append(suffix);
    tempPath = tempDir / name;

    const int fd = ::open(tempPath.c_str(), O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd >= 0) {
      ::close(fd);
      return tempPath;
    }

    if (errno == EEXIST) {
      continue;
    }

    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  return std::unexpected(make_error_code(UtilsError::ioError));
}

Result<std::filesystem::path>
createTemporaryDirectory(std::string_view prefix) {
  std::error_code ec;
  auto tempDir = std::filesystem::temp_directory_path(ec);
  if (ec) {
    return std::unexpected(ec); // Error getting temp path itself
  }
  if (!std::filesystem::exists(tempDir, ec) ||
      !std::filesystem::is_directory(tempDir, ec)) {
    if (ec)
      return std::unexpected(ec); // Error checking existence or type
    return std::unexpected(make_error_code(UtilsError::tempDirectoryError));
  }
  std::filesystem::path path;

  for (size_t i = 0; i < tempCreationRetries; ++i) {
    std::string name;
    name.reserve(prefix.size() + randomNameLen);
    name.append(prefix);
    name.append(generateRandomString(randomNameLen));
    path = tempDir / name;
    if (std::filesystem::create_directory(path, ec)) {
      return path;
    }
    // If creation failed and it's not due to file_exists (which implies a
    // race on name) then it's a persistent error, so return it immediately.
    if (ec && ec != std::make_error_code(std::errc::file_exists)) {
      return std::unexpected(ec);
    }
    // If ec is set to file_exists, we continue the loop to try another name.
    // If ec is not set, it means create_directory returned false for some
    // other reason but didn't set a specific error (unlikely for
    // create_directory but possible for generic errors or custom filesystem
    // implementations), in which case we continue trying.
  }
  return std::unexpected(
      make_error_code(UtilsError::ioError)); // All retries failed or
                                             // unspecified error
}

} // namespace utils
