// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/file.h"
#include "utils/path.h"
#include "utils/scoped_fd.h"
#include <array>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <limits>
#include <sys/stat.h>
#include <type_traits>
#include <unistd.h>
#include <vector>

namespace utils {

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

template <typename Container>
Result<Container> readFromPath(int directoryFd, const ::std::filesystem::path& path) {
  if (hasEmbeddedNul(path)) {
    return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
  }

  int rawFd = -1;
  do {
    errno = 0;
    rawFd = ::openat(directoryFd, path.c_str(), O_RDONLY | O_CLOEXEC);
  } while (rawFd == -1 && errno == EINTR);
  if (rawFd == -1) {
    const int err = errno;
    return ::std::unexpected(errorFromErrno(err));
  }
  ScopedFd fd(rawFd);

  Container content;
  ::std::array<char, readChunkSize> chunk{};

  while (true) {
    errno = 0;
    const ssize_t bytesRead = ::read(fd.get(), chunk.data(), chunk.size());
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
      content.reserve(static_cast<size_t>(status.st_size) + chunk.size());
    }

    if constexpr (::std::is_same_v<Container, ::std::string>) {
      content.append(chunk.data(), count);
    } else {
      const auto oldSize = content.size();
      content.resize(oldSize + count);
      ::std::memcpy(content.data() + oldSize, chunk.data(), count);
    }
  }

  return content;
}

Result<void> writeToPath(const ::std::filesystem::path& path, const void* data,
                         size_t size, ::std::ios_base::openmode mode) {
  if (hasEmbeddedNul(path)) {
    return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
  }
  if (size >
      static_cast<size_t>(::std::numeric_limits<::std::streamsize>::max())) {
    return ::std::unexpected(make_error_code(UtilsError::fileTooLarge));
  }

  errno = 0;
  ::std::ofstream file(path, mode);
  if (!file.is_open()) {
    const int err = errno;
    return ::std::unexpected(errorFromErrno(err));
  }

  if (size > 0) {
    errno = 0;
    file.write(static_cast<const char*>(data),
               static_cast<::std::streamsize>(size));
    if (!file) {
      const int err = errno;
      return ::std::unexpected(errorFromErrno(err));
    }
  }

  errno = 0;
  file.flush();
  if (!file) {
    const int err = errno;
    return ::std::unexpected(errorFromErrno(err));
  }

  errno = 0;
  file.close();
  if (!file) {
    const int err = errno;
    return ::std::unexpected(errorFromErrno(err));
  }

  return {};
}

} // namespace

Result<::std::vector<::std::byte>>
readBinaryFile(const ::std::filesystem::path& path) {
  return readFromPath<::std::vector<::std::byte>>(AT_FDCWD, path);
}

Result<::std::string> readTextFile(const ::std::filesystem::path& path) {
  return readTextFileAt(AT_FDCWD, path);
}

Result<::std::string> readTextFileAt(int directoryFd, const ::std::filesystem::path& name) {
  return readFromPath<::std::string>(directoryFd, name);
}

Result<void> writeTextFile(const ::std::filesystem::path& path,
                           ::std::string_view content) {
  // Open in binary mode to prevent platform-specific newline translation (e.g.,
  // \n -> \r\n on Windows). This ensures byte-exact writing of text content as
  // provided.
  return writeToPath(path, content.data(), content.size(),
                     ::std::ios::out | ::std::ios::trunc | ::std::ios::binary);
}

Result<void> appendToFile(const ::std::filesystem::path& path,
                          ::std::string_view content) {
  return writeToPath(path, content.data(), content.size(),
                     ::std::ios::out | ::std::ios::app | ::std::ios::binary);
}

} // namespace utils

