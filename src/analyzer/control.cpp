// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "utils/scoped_fd.h"
#include "utils/types.h"

#include <csignal>
#include <sys/syscall.h>
#include <unistd.h>

utils::Result<void> ProcessAnalyzer::sendSignal(int pid, int signal) const {
    // Opened before the check, so a process that gets the PID later never receives the signal.
    const utils::ScopedFd pidfd(static_cast<int>(::syscall(SYS_pidfd_open, pid, 0U)));
    const auto check = Internal::checkControlTarget(procPath, pid);
    if (!check) return check;

    // Linux before 5.3, some container filters and thread IDs give no pidfd. Then the number has to do.
    return Internal::controlResult(pidfd.get() >= 0
        ? ::syscall(SYS_pidfd_send_signal, pidfd.get(), signal, nullptr, 0U)
        : ::kill(pid, signal));
}
