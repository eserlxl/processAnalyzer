// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/file.h"
#include "utils/path.h"
#include "utils/scoped_fd.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace process_analyzer::utils {

namespace {

constexpr size_t readChunkSize = 8192;

::std::error_code errorFromErrno(int err) {
  switch (err) {
    case ENOENT:
      return make_error_code(UtilsError::fileNotFound);
    case ENOTDIR:
      return make_error_code(UtilsError::notADirectory);
    case EACCES:
    case EPERM:
      return make_error_code(UtilsError::permissionDenied);
    default:
      if (err == 0) {
        return make_error_code(UtilsError::ioError);
      }
      return {err, ::std::generic_category()};
  }
}

} // namespace

Result<::std::string> readTextFile(const ::std::filesystem::path& path) {
  return readTextFileAt(AT_FDCWD, path);
}

Result<::std::string> readTextFileAt(int directoryFd, const ::std::filesystem::path& name, size_t limit) {
  if (hasEmbeddedNul(name)) {
    return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
  }

  int rawFd = -1;
  do {
    errno = 0;
    rawFd = ::openat(directoryFd, name.c_str(), O_RDONLY | O_CLOEXEC);
  } while (rawFd == -1 && errno == EINTR);
  if (rawFd == -1) {
    const int err = errno;
    return ::std::unexpected(errorFromErrno(err));
  }
  ScopedFd fd(rawFd);

  ::std::string content;
  ::std::array<char, readChunkSize> chunk{};

  while (content.size() < limit) {
    errno = 0;
    const ssize_t bytesRead = ::read(fd.get(), chunk.data(), ::std::min(chunk.size(), limit - content.size()));
    if (bytesRead < 0) {
      if (errno == EINTR) {
        continue;
      }
      const int err = errno;
      return ::std::unexpected(errorFromErrno(err));
    }
    if (bytesRead == 0) {
      break;
    }

    const auto count = static_cast<size_t>(bytesRead);
    if (count > content.max_size() || content.size() > content.max_size() - count) {
      return ::std::unexpected(make_error_code(UtilsError::fileTooLarge));
    }

    // Without its size, a large file would be copied again each time the buffer grows.
    // One more chunk leaves room for a log that gets longer in the meantime.
    struct stat status{};
    if (content.empty() && count == chunk.size() && ::fstat(fd.get(), &status) == 0 && S_ISREG(status.st_mode)) {
      content.reserve(::std::min(limit, static_cast<size_t>(status.st_size) + chunk.size()));
    }

    content.append(chunk.data(), count);
  }

  return content;
}

} // namespace process_analyzer::utils

