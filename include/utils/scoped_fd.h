// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <unistd.h>
#include <utility>

namespace process_analyzer::utils {

class ScopedFd {
public:
  explicit ScopedFd(int descriptor) noexcept : fd(descriptor) {}
  ~ScopedFd() { close(); }

  ScopedFd(const ScopedFd&) = delete;
  ScopedFd& operator=(const ScopedFd&) = delete;
  ScopedFd(ScopedFd&&) = delete;
  ScopedFd& operator=(ScopedFd&&) = delete;

  [[nodiscard]] int get() const noexcept { return fd; }

  int close() noexcept {
    if (fd < 0) return 0;
    return ::close(std::exchange(fd, -1));
  }

private:
  int fd;
};

} // namespace process_analyzer::utils
