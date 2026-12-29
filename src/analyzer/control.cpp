// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "utils/scoped_fd.h"
#include "utils/types.h"

#include <cerrno>
#include <csignal>
#include <sys/syscall.h>
#include <unistd.h>

namespace process_analyzer {

// An older C library does not name these calls of Linux 5.1 and 5.3. The kernel answers the number -1 with ENOSYS.
#ifndef SYS_pidfd_send_signal
#define SYS_pidfd_send_signal (-1)
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open (-1)
#endif

utils::Result<void> ProcessAnalyzer::sendSignal(int pid, int signal) const {
    // Open before the check so the descriptor still refers to the same process if the PID is reused.
    const utils::ScopedFd pidfd(static_cast<int>(::syscall(SYS_pidfd_open, pid, 0U)));
    const int openError = errno;
    const auto check = Internal::checkControlTarget(procPath, pid);
    if (!check) return check;

    if (pidfd.get() >= 0) {
        return Internal::controlResult(::syscall(SYS_pidfd_send_signal, pidfd.get(), signal, nullptr, 0U));
    }
    switch (openError) {
        case ENOSYS: // Linux before 5.3
        case EPERM:  // A system call filter can block pidfd_open.
            return Internal::controlResult(::kill(pid, signal));
        case ESRCH:
        case EINVAL:
        case ENOENT:
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
        default:
            return std::unexpected(std::error_code(openError, std::generic_category()));
    }
}

} // namespace process_analyzer
