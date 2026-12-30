// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/internal/helpers.h"
#include "utils/file.h"
#include "utils/path.h"
#include "utils/string.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <filesystem>
#include <pwd.h>
#include <ranges>
#include <string>
#include <unistd.h>
#include <utility>

namespace fs = std::filesystem;

namespace process_analyzer::Internal {

namespace {

// The caller closes the descriptor.
utils::Result<int> openDirectory(const fs::path& path) {
    int fd;
    do {
        fd = ::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return std::unexpected(std::error_code(errno, std::generic_category()));
    return fd;
}

std::error_code directoryError(const std::error_code& ec, utils::UtilsError missingError) {
    if (ec == std::errc::no_such_file_or_directory || ec == std::errc::no_such_process) {
        return utils::make_error_code(missingError);
    }
    // A proc filesystem mounted with hidepid=1 answers EPERM.
    if (ec == std::errc::permission_denied || ec == std::errc::operation_not_permitted) {
        return utils::make_error_code(utils::UtilsError::analyzerPermissionDenied);
    }
    if (ec == std::errc::not_a_directory) return utils::make_error_code(utils::UtilsError::notADirectory);
    return ec;
}

} // namespace

utils::Result<ProcessDirectory> ProcessDirectory::open(const fs::path& procPath, pid_t pid) {
    const auto path = procPath / std::to_string(pid);
    if (utils::hasEmbeddedNul(path)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
    }
    const auto fd = openDirectory(path);
    if (!fd) return std::unexpected(processDirectoryError(procPath, fd.error()));
    return utils::Result<ProcessDirectory>{std::in_place, *fd, pid};
}

utils::Result<std::string> ProcessDirectory::readFile(const char* name, std::size_t limit) const {
    return utils::readTextFileAt(fd.get(), name, limit);
}

utils::Result<std::string> ProcessDirectory::readOwnFile(const char* name) const {
    auto content = readFile(name);
    // A file can be absent on a live process. The PID may already name another process by now.
    if (!content && (content.error() == std::errc::no_such_process ||
                     content.error() == std::errc::no_such_file_or_directory) &&
        !readFile("stat")) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    }
    return content;
}

utils::Result<std::string> readProcessFile(const fs::path& procPath, pid_t pid, const char* name) {
    return ProcessDirectory::open(procPath, pid).and_then(
        [name](const auto& directory) { return directory.readOwnFile(name); });
}

utils::Result<std::string> ProcessDirectory::readLink(const char* name) const {
    std::array<char, PATH_MAX> target;
    const auto size = ::readlinkat(fd.get(), name, target.data(), target.size());
    if (size < 0) return std::unexpected(std::error_code(errno, std::generic_category()));
    return std::string(target.data(), static_cast<size_t>(size));
}

utils::Result<bool> ProcessDirectory::anyOpenFile(const fs::path& procPath,
                                                   const std::function<bool(const std::string&)>& match) const {
    std::error_code ec;
    fs::directory_iterator it(procPath / std::to_string(pid) / "fd", ec);
    if (ec) return std::unexpected(processDirectoryError(procPath, ec));
    for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
        const auto name = it->path().filename().string();
        if (!utils::parseInteger<int>(name)) continue;
        // Following the link could block on an unresponsive mount.
        const auto target = readLink(("fd/" + name).c_str());
        if (!target) {
            // A descriptor may have closed since the directory was listed.
            if (target.error() == std::errc::no_such_file_or_directory ||
                target.error() == std::errc::filename_too_long) continue;
            ec = target.error();
            break;
        }
        if (match(*target)) return true;
    }
    if (ec) return std::unexpected(directoryError(ec, utils::UtilsError::analyzerProcessNotFound));
    return false;
}

std::string ProcessRecordContext::userName(uid_t uid) {
    if (auto it = userNames.find(uid); it != userNames.end()) return it->second;

    constexpr size_t initialBufferSize = 1024;
    std::vector<char> buffer(initialBufferSize);
    struct passwd entry{};
    struct passwd* account = nullptr;
    int error = 0;
    do {
        error = ::getpwuid_r(uid, &entry, buffer.data(), buffer.size(), &account);
        if (error == ERANGE) buffer.resize(buffer.size() * 2);
    } while (error == ERANGE || error == EINTR);
    // After a failed lookup, the next process of the same user may still get the name.
    // A few failures per user are enough, or a dead account service would delay every process.
    constexpr int maxFailedLookups = 3;
    if (error != 0 && ++failedLookups[uid] < maxFailedLookups) return std::to_string(uid);
    // An unknown user ID is remembered too, so one scan asks for it only once.
    return userNames.try_emplace(uid, account != nullptr ? account->pw_name : std::to_string(uid)).first->second;
}

std::error_code processDirectoryError(const fs::path& procPath, const std::error_code& ec) {
    const auto error = directoryError(ec, utils::UtilsError::analyzerProcessNotFound);
    if (error == utils::UtilsError::analyzerProcessNotFound) {
        if (const auto check = checkDirectory(procPath); !check) return check.error();
    }
    return error;
}

bool isResourceExhaustion(const std::error_code& ec) {
    return ec == std::errc::too_many_files_open || ec == std::errc::too_many_files_open_in_system
        || ec == std::errc::not_enough_memory;
}

utils::Result<std::vector<std::pair<int, std::string>>> listNumericDirectories(const fs::path& path) {
    std::error_code ec;
    fs::directory_iterator it(path, ec);
    if (ec) return std::unexpected(directoryError(ec, utils::UtilsError::fileNotFound));

    std::vector<std::pair<int, std::string>> entries;
    for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
        auto name = it->path().filename().string();
        auto id = utils::parseInteger<int>(name);
        if (!id || *id <= 0) continue;

        std::error_code statusEc;
        if (it->is_directory(statusEc)) {
            entries.emplace_back(*id, std::move(name));
        } else if (statusEc && statusEc != std::errc::no_such_file_or_directory) {
            return std::unexpected(directoryError(statusEc, utils::UtilsError::fileNotFound));
        }
    }
    if (ec && ec != std::errc::no_such_file_or_directory) {
        return std::unexpected(directoryError(ec, utils::UtilsError::fileNotFound));
    }
    std::ranges::sort(entries, {}, &std::pair<int, std::string>::first);
    return entries;
}

utils::Result<void> checkDirectory(const fs::path& path) {
    const auto fd = openDirectory(path);
    if (!fd) return std::unexpected(directoryError(fd.error(), utils::UtilsError::fileNotFound));
    ::close(*fd);
    return {};
}

bool isNonLeaderThread(pid_t pid, std::string_view status) {
    constexpr std::string_view prefix = "Tgid:";
    for (const auto line : status | std::views::split('\n')) {
        const std::string_view field(line);
        if (field.starts_with(prefix)) {
            const auto tgid = utils::parseInteger<pid_t>(utils::trim(field.substr(prefix.size())));
            return tgid && *tgid != pid;
        }
    }
    return false;
}

utils::Result<void> checkControlTarget(const fs::path& procPath, pid_t pid) {
    const auto self = utils::readTextFile(procPath / "self/status");
    if (pid > 0 && !self) {
        if (const auto check = checkDirectory(procPath); !check) return std::unexpected(check.error());
        // Any other failure, such as too many open files, says nothing about the proc tree.
        if (self.error() != utils::UtilsError::fileNotFound) return std::unexpected(self.error());
    }
    const auto number = std::to_string(::getpid());
    // NStgid lists the numbers of this process from the namespace of the mount down to its own, so a second
    // one means an outer namespace. A kernel without PID namespaces does not have that line.
    if (pid <= 0 || !self || !self->contains("\nTgid:\t" + number + "\n")
        || self->contains("\nNStgid:\t" + number + "\t")) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
    }
    const auto status = readProcessFile(procPath, pid, "status");
    if (!status) return std::unexpected(status.error());
    if (isNonLeaderThread(pid, *status)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    }
    return {};
}

utils::Result<void> controlResult(long returned) {
    if (returned == 0) return {};
    switch (errno) {
        case ESRCH:
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
        case EPERM:
        case EACCES:
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
        case EINVAL:
            return std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument));
        default:
            return std::unexpected(std::error_code(errno, std::generic_category()));
    }
}

std::vector<std::string_view> splitFields(std::string_view line) {
    constexpr std::string_view blanks = " \t\n";
    std::vector<std::string_view> fields;
    while (true) {
        line.remove_prefix(std::min(line.find_first_not_of(blanks), line.size()));
        if (line.empty()) {
            return fields;
        }
        fields.push_back(line.substr(0, line.find_first_of(blanks)));
        line.remove_prefix(fields.back().size());
    }
}

bool parseField(std::string_view field, double& out) {
    const auto value = utils::toDouble(field);
    if (value) out = *value;
    return value.has_value();
}

bool parseCounters(std::span<const std::string_view> fields, std::span<uint64_t* const> counters) {
    if (fields.size() < counters.size()) return false;
    uint64_t ignored = 0;
    for (size_t i = 0; i < fields.size(); ++i) {
        auto& counter = i < counters.size() && counters[i] ? *counters[i] : ignored;
        if (!parseField(fields[i], counter)) return false;
    }
    return true;
}

uint64_t counterDelta(uint64_t before, uint64_t after) noexcept {
    return after > before ? after - before : 0;
}

double counterRate(uint64_t before, uint64_t after, std::chrono::steady_clock::duration elapsed) noexcept {
    const double seconds = std::chrono::duration<double>(elapsed).count();
    return seconds > 0.0 ? static_cast<double>(counterDelta(before, after)) / seconds : 0.0;
}

} // namespace process_analyzer::Internal
