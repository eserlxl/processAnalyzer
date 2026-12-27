// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/system.h"
#include "utils/path.h"
#include "utils/scoped_fd.h"

// C system headers
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

// C++ standard library headers
#include <array>
#include <filesystem>
#include <mutex>
#include <string>
#include <utility>

namespace utils {

namespace {
    constexpr size_t bufferSize = 4096;
    constexpr int signalExitCodeBase = 128;
    std::mutex envMutex;

    // Starts /bin/sh -c with its standard output and error on the given descriptors; returns 0 or an errno value.
    int spawnShell(std::string command, int stdoutFd, int stderrFd, pid_t& child) {
        posix_spawn_file_actions_t actions;
        if (const int err = ::posix_spawn_file_actions_init(&actions); err != 0) return err;
        std::array redirects{std::pair{stdoutFd, STDOUT_FILENO}, std::pair{stderrFd, STDERR_FILENO}};
        // Redirecting stdout first would overwrite the error pipe if it occupies fd 1.
        if (stderrFd == STDOUT_FILENO) std::swap(redirects[0], redirects[1]);
        int err = 0;
        for (const auto& [from, to] : redirects) {
            err = ::posix_spawn_file_actions_adddup2(&actions, from, to);
            if (err != 0) break;
        }
        if (err == 0) {
            std::string shell = "/bin/sh";
            std::string flag = "-c";
            const std::array<char*, 4> argv{shell.data(), flag.data(), command.data(), nullptr};
            // setEnv() and unsetEnv() must not change the environment while it is copied.
            const std::scoped_lock lock(envMutex);
            err = ::posix_spawn(&child, shell.c_str(), &actions, nullptr, argv.data(), environ);
        }
        ::posix_spawn_file_actions_destroy(&actions);
        return err;
    }
} // namespace

Result<::std::string> getEnv(::std::string_view name) {
    if (name.empty() || name.contains('=') || name.contains('\0')) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    // std::getenv requires a null-terminated string, so we might need to convert.
    // A string_view doesn't guarantee null termination.
    std::scoped_lock lock(envMutex);
    char* value = std::getenv(std::string(name).c_str());
    if (value) {
        return ::std::string(value);
    }
    return ::std::unexpected(make_error_code(UtilsError::envVarNotFound));
}

Result<CommandOutput> executeCommand(::std::string_view command) {
    if (command.empty() || command.contains('\0')) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    const auto failure = [](int err) { return std::unexpected(std::error_code(err, std::generic_category())); };

    std::array<int, 2> ends{};
    if (::pipe2(ends.data(), O_CLOEXEC) != 0) return failure(errno);
    ScopedFd stdoutRead(ends[0]);
    ScopedFd stdoutWrite(ends[1]);
    if (::pipe2(ends.data(), O_CLOEXEC) != 0) return failure(errno);
    ScopedFd stderrRead(ends[0]);
    ScopedFd stderrWrite(ends[1]);

    pid_t child = -1;
    if (const int err = spawnShell(std::string(command), stdoutWrite.get(), stderrWrite.get(), child); err != 0) {
        return failure(err);
    }
    // A pipe ends when nobody can write to it any more, so our copies go first.
    stdoutWrite.close();
    stderrWrite.close();

    CommandOutput output{};
    const std::array<std::string*, 2> texts{&output.stdoutStr, &output.stderrStr};
    std::array<pollfd, 2> pipes{
        pollfd{.fd = stdoutRead.get(), .events = POLLIN, .revents = 0},
        pollfd{.fd = stderrRead.get(), .events = POLLIN, .revents = 0},
    };
    std::array<char, bufferSize> buffer{};
    int readError = 0;
    // Both pipes are read together, or a full one would stop the command. A pipe
    // that has ended gets the descriptor -1, which poll() skips.
    while (readError == 0 && (pipes[0].fd >= 0 || pipes[1].fd >= 0)) {
        if (::poll(pipes.data(), pipes.size(), -1) < 0) {
            if (errno != EINTR) readError = errno;
            continue;
        }
        for (size_t i = 0; i < pipes.size(); ++i) {
            if (pipes[i].revents == 0) continue;
            const ssize_t size = ::read(pipes[i].fd, buffer.data(), buffer.size());
            if (size > 0) {
                texts[i]->append(buffer.data(), static_cast<size_t>(size));
            } else if (size == 0) {
                pipes[i].fd = -1;
            } else if (errno != EINTR) {
                readError = errno;
            }
        }
    }
    // After a failed read the command must not wait for a reader that never comes.
    stdoutRead.close();
    stderrRead.close();

    int status = 0;
    pid_t waited = -1;
    do {
        waited = ::waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0) {
        if (errno != ECHILD) return failure(errno);
        output.exitCode = -1;
    } else {
        output.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : signalExitCodeBase + WTERMSIG(status);
    }
    if (readError != 0) return failure(readError);
    return output;
}



// setEnv: Sets or modifies an environment variable.
Result<void> setEnv(::std::string_view name, ::std::string_view value) {
    if (name.empty() || name.contains('=') || name.contains('\0') || value.contains('\0')) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    std::scoped_lock lock(envMutex);
    const ::std::string nameStr(name);
    const ::std::string valueStr(value);
    if (::setenv(nameStr.c_str(), valueStr.c_str(), 1) != 0) {
        return ::std::unexpected(std::error_code(errno, ::std::generic_category()));
    }
    return {};
}

// unsetEnv: Unsets or removes an environment variable.
Result<void> unsetEnv(::std::string_view name) {
    if (name.empty() || name.contains('=') || name.contains('\0')) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    std::scoped_lock lock(envMutex);
    const ::std::string nameStr(name);
    if (::unsetenv(nameStr.c_str()) != 0) {
        return ::std::unexpected(std::error_code(errno, ::std::generic_category()));
    }
    return {};
}

// getCurrentWorkingDirectory: Retrieves the application's current working directory.
Result<::std::filesystem::path> getCurrentWorkingDirectory() {
    std::error_code ec;
    auto cwd = std::filesystem::current_path(ec);
    if (ec) {
        return ::std::unexpected(ec);
    }
    return cwd;
}

// setCurrentWorkingDirectory: Changes the application's current working directory.
Result<void> setCurrentWorkingDirectory(const ::std::filesystem::path& path) {
    if (path.empty() || hasEmbeddedNul(path)) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    std::error_code ec;
    std::filesystem::current_path(path, ec);
    if (ec) {
        return ::std::unexpected(ec);
    }
    return {};
}

} // namespace utils
