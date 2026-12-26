// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/filesystem_operations.h"
#include "utils/path.h"
#include "utils/scoped_fd.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdlib>
#include <limits>
#include <vector>
#include <fcntl.h> // For open, O_CLOEXEC etc.
#include <system_error>

#ifdef __linux__
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <pwd.h>
#include <grp.h>
#endif

namespace utils {

namespace {
constexpr size_t copyBufferSize = 8192;
constexpr std::string_view tempTemplatePlaceholder = "XXXXXX";

bool isValidTempAffix(std::string_view affix) {
  return !affix.contains('/') && !affix.contains('\0');
}

Result<std::filesystem::path> resolveTempDirectory() {
  std::error_code ec;
  auto tempDir = std::filesystem::temp_directory_path(ec);
  if (ec) {
    return std::unexpected(ec);
  }
  if (!std::filesystem::exists(tempDir, ec) ||
      !std::filesystem::is_directory(tempDir, ec)) {
    if (ec) {
      return std::unexpected(ec);
    }
    return std::unexpected(make_error_code(UtilsError::tempDirectoryError));
  }
  return tempDir;
}

struct OpenTempFile {
  std::filesystem::path path;
  int fd = -1;
};

Result<OpenTempFile> createTempFileIn(const std::filesystem::path& dir,
                                      std::string_view prefix,
                                      std::string_view suffix) {
  if (!isValidTempAffix(prefix) || !isValidTempAffix(suffix) ||
      suffix.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
    return std::unexpected(make_error_code(UtilsError::invalidArgument));
  }

  std::string name;
  name.reserve(prefix.size() + tempTemplatePlaceholder.size() + suffix.size());
  name.append(prefix);
  name.append(tempTemplatePlaceholder);
  name.append(suffix);

  std::string tmpl = (dir / name).native();
  const int fd =
      ::mkostemps(tmpl.data(), static_cast<int>(suffix.size()), O_CLOEXEC);
  if (fd < 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  return OpenTempFile{.path = std::filesystem::path(std::move(tmpl)), .fd = fd};
}

#ifdef __linux__
constexpr std::string_view stagedPrefix = ".moveFile.";
constexpr std::string_view stagedSuffix = ".tmp";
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

  auto staged = createTempFileIn(destDir, stagedPrefix, stagedSuffix);
  if (!staged) {
    return std::unexpected(staged.error());
  }

  ScopedFd dstFd(staged->fd);
  std::filesystem::path stagedPath = std::move(staged->path);
  StagedPathGuard guard(stagedPath);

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

  // A save during the copy changes the file or puts another one under its name.
  struct stat now {};
  if (::lstat(source.c_str(), &now) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  if (now.st_dev != srcStat.st_dev || now.st_ino != srcStat.st_ino ||
      now.st_size != srcStat.st_size ||
      now.st_mtim.tv_sec != srcStat.st_mtim.tv_sec ||
      now.st_mtim.tv_nsec != srcStat.st_mtim.tv_nsec) {
    return std::unexpected(std::make_error_code(std::errc::device_or_resource_busy));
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

  auto reserved = createTempFileIn(destDir, stagedPrefix, stagedSuffix);
  if (!reserved) {
    return std::unexpected(reserved.error());
  }
  ScopedFd fd(reserved->fd);
  fd.close();

  if (::unlink(reserved->path.c_str()) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  if (::symlink(linkTarget.c_str(), reserved->path.c_str()) != 0) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  return std::move(reserved->path);
}
#endif

Result<std::filesystem::file_type> entryType(const std::filesystem::path& path,
                                             bool followSymlinks) {
  if (hasEmbeddedNul(path)) {
    return std::unexpected(make_error_code(UtilsError::invalidArgument));
  }
  std::error_code ec;
  const auto status = followSymlinks ? std::filesystem::status(path, ec)
                                     : std::filesystem::symlink_status(path, ec);
  if (ec == std::errc::not_a_directory) {
    return std::unexpected(make_error_code(UtilsError::notADirectory));
  }
  if (status.type() == std::filesystem::file_type::not_found) {
    return std::unexpected(make_error_code(UtilsError::fileNotFound));
  }
  if (ec) {
    return std::unexpected(ec);
  }
  return status.type();
}

Result<void> checkIsDirectory(const std::filesystem::path& path) {
  const auto type = entryType(path, true);
  if (!type) {
    return std::unexpected(type.error());
  }
  if (*type != std::filesystem::file_type::directory) {
    return std::unexpected(make_error_code(UtilsError::notADirectory));
  }
  return {};
}

Result<std::filesystem::path> createParentDirectory(const std::filesystem::path& path) {
  const auto name = path.filename();
  if (name.empty() || name == "." || name == "..") {
    return std::unexpected(make_error_code(UtilsError::invalidArgument));
  }
  auto parent = path.parent_path();
  if (parent.empty()) {
    return std::filesystem::path(".");
  }
  if (auto result = createDirectories(parent); !result) {
    return std::unexpected(result.error());
  }
  return parent;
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
    if (hasEmbeddedNul(path)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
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
    // A trailing slash makes the kernel follow a final directory symlink.
    const bool trailingSlash = !path.has_filename();
    const auto entry = trailingSlash ? path.parent_path() : path;
    const auto name = entry.filename();
    if (name == "." || name == ".." || (name.empty() && entry.is_absolute())) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    const auto type = entryType(entry, false);
    std::error_code ec;
    bool removed = false;
    if (!type) {
        ec = type.error();
    } else if (trailingSlash && *type != std::filesystem::file_type::directory &&
               *type != std::filesystem::file_type::symlink) {
        return std::unexpected(make_error_code(UtilsError::notADirectory));
    } else if (recursive && *type == std::filesystem::file_type::directory) {
        removed = std::filesystem::remove_all(entry, ec) > 0;
    } else {
        removed = std::filesystem::remove(entry, ec);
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
    if (hasEmbeddedNul(source) || hasEmbeddedNul(destination)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    const bool regularSource = std::filesystem::is_regular_file(source, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    if (!regularSource) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    if (auto parent = createParentDirectory(destination); !parent) {
        return std::unexpected(parent.error());
    }
    std::filesystem::copy_file(source, destination, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return {};
}

Result<void> moveFile(const std::filesystem::path& source, const std::filesystem::path& destination) {
    if (hasEmbeddedNul(destination)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    const auto type = entryType(source, false);
    if (!type) {
        return std::unexpected(type.error());
    }

    const auto parent = createParentDirectory(destination);
    if (!parent) {
        return std::unexpected(parent.error());
    }

    // rename() turns a link moved onto its target into a link to itself, and the file is gone.
    struct stat destinationStat {};
    if (::lstat(destination.c_str(), &destinationStat) == 0) {
        for (const auto look : {::lstat, ::stat}) {
            struct stat sourceStat {};
            if (look(source.c_str(), &sourceStat) == 0 && sourceStat.st_dev == destinationStat.st_dev &&
                sourceStat.st_ino == destinationStat.st_ino) {
                return std::unexpected(make_error_code(UtilsError::invalidArgument));
            }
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
    Result<std::filesystem::path> stagedResult =
        std::unexpected(make_error_code(UtilsError::invalidArgument));
    if (*type == std::filesystem::file_type::regular) {
        stagedResult = stageRegularFile(source, *parent);
    } else if (*type == std::filesystem::file_type::symlink) {
        stagedResult = stageSymlink(source, *parent);
    }

    if (!stagedResult) {
        return std::unexpected(stagedResult.error());
    }

    StagedPathGuard stagedGuard(*stagedResult);
    std::filesystem::rename(*stagedResult, destination, ec);
    if (ec) {
        return std::unexpected(ec);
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
    if (hasEmbeddedNul(targetPath) || hasEmbeddedNul(linkPath)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    if (auto parent = createParentDirectory(linkPath); !parent) {
        return std::unexpected(parent.error());
    }

    std::error_code ec;
    std::filesystem::create_symlink(targetPath, linkPath, ec);
    if (ec) {
        return std::unexpected(ec);
    }
    return {};
}

Result<std::filesystem::path> readSymlink(const std::filesystem::path& linkPath) {
    if (hasEmbeddedNul(linkPath)) {
        return std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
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
  auto tempDir = resolveTempDirectory();
  if (!tempDir) {
    return std::unexpected(tempDir.error());
  }

  auto created = createTempFileIn(*tempDir, prefix, suffix);
  if (!created) {
    return std::unexpected(created.error());
  }
  ScopedFd fd(created->fd);
  if (fd.close() != 0) {
    const int err = errno;
    ::unlink(created->path.c_str());
    return std::unexpected(std::error_code(err, std::generic_category()));
  }
  return std::move(created->path);
}

Result<std::filesystem::path>
createTemporaryDirectory(std::string_view prefix) {
  if (!isValidTempAffix(prefix)) {
    return std::unexpected(make_error_code(UtilsError::invalidArgument));
  }
  auto tempDir = resolveTempDirectory();
  if (!tempDir) {
    return std::unexpected(tempDir.error());
  }

  std::string name;
  name.reserve(prefix.size() + tempTemplatePlaceholder.size());
  name.append(prefix);
  name.append(tempTemplatePlaceholder);

  std::string tmpl = (*tempDir / name).native();
  if (::mkdtemp(tmpl.data()) == nullptr) {
    return std::unexpected(std::error_code(errno, std::generic_category()));
  }
  return std::filesystem::path(std::move(tmpl));
}

} // namespace utils
