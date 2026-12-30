// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/types.h"
#include "utils/string.h"
#include "analyzer/internal/helpers.h"

#include <cerrno>
#include <fcntl.h>
#include <sstream>
#include <string>
#include <vector>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <linux/magic.h>
#include <ranges>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <type_traits>
#include <unistd.h>
#include <algorithm>
#include <utility>

namespace process_analyzer {

namespace {

constexpr int kilobyteSize = 1024;
constexpr int parseIntegerBase = 10;
// Like ps. Any user can start many processes with megabytes of arguments, and a search keeps the text of all.
constexpr std::size_t maxCmdlineBytes = std::size_t{128} * 1024;

// Some record fields are signed even though the kernel only prints counts.
bool parseCount(std::string_view field, auto& out) {
    return !field.starts_with('-') && Internal::parseField(field, out);
}

template <typename Info>
bool parseStatFile(pid_t pid, std::string_view statContent, Info& info) {
    const auto startParen = statContent.find('(');
    const auto endParen = statContent.rfind(')');
    if (startParen == std::string_view::npos || endParen == std::string_view::npos || endParen < startParen) {
        // A thread can still be listed by its directory ID when the name is missing.
        info.name = "Unknown";
        return std::is_same_v<Info, ThreadInfo>;
    }
    if (utils::parseInteger<pid_t>(utils::trim(statContent.substr(0, startParen))) != pid) return false;
    info.name = statContent.substr(startParen + 1, endParen - startParen - 1);

    // Offsets from state, field 3 of /proc/<pid>/stat.
    constexpr size_t userTime = 11;
    constexpr size_t kernelTime = 12;
    const auto fields = Internal::splitFields(statContent.substr(endParen + 1));
    if (fields.size() <= kernelTime || fields[0].size() != 1 ||
        !parseCount(fields[userTime], info.cpuUserTimeTicks) ||
        !parseCount(fields[kernelTime], info.cpuKernelTimeTicks)) return false;
    info.state = fields[0];

    if constexpr (std::is_same_v<Info, ProcessInfo>) {
        constexpr size_t priority = 15;
        constexpr size_t nice = 16;
        constexpr size_t threads = 17;
        constexpr size_t startTime = 19;
        constexpr size_t vsize = 20;
        constexpr size_t rss = 21;
        uint64_t virtualBytes = 0;
        long long residentPages = 0;
        if (fields.size() <= rss || !parseCount(fields[1], info.ppid) ||
            !Internal::parseField(fields[priority], info.priority) || !Internal::parseField(fields[nice], info.nice) ||
            !parseCount(fields[threads], info.threadCount) || !parseCount(fields[startTime], info.startTimeTicks) ||
            !Internal::parseField(fields[vsize], virtualBytes) || !parseCount(fields[rss], residentPages)) return false;

        const auto pageKb = sysconf(_SC_PAGESIZE) / kilobyteSize;
        if (pageKb <= 0 || residentPages > std::numeric_limits<long long>::max() / pageKb) return false;
        info.virtualMemoryKB = static_cast<long long>(virtualBytes / kilobyteSize);
        info.residentMemoryKB = residentPages * pageKb;
    }
    return true;
}

void parseStatusFile(ProcessInfo& info, std::string_view statusContent, Internal::ProcessRecordContext& context) {
    for (const auto part : statusContent | std::views::split('\n')) {
        const std::string_view line(part);
        const auto label = line.substr(0, line.find_first_of(" \t"));
        const auto values = line.substr(label.size());
        if (label == "Uid:") {
            constexpr size_t uidCount = 4;
            const auto ids = Internal::splitFields(values);
            const auto validUid = [](auto id) { return utils::parseInteger<uid_t>(id).has_value(); };
            if (ids.size() == uidCount && std::ranges::all_of(ids | std::views::drop(1), validUid) &&
                Internal::parseField(ids[0], info.uid)) {
                info.uidKnown = true;
                info.username = context.userName(info.uid);
            }
        } else if (label == "VmSize:" || label == "VmRSS:" || label == "VmSwap:") {
            const auto fields = Internal::splitFields(values);
            if (fields.size() == 2 && fields[1] == "kB") {
                if (label == "VmSize:") parseCount(fields[0], info.virtualMemoryKB);
                if (label == "VmRSS:") parseCount(fields[0], info.residentMemoryKB);
                if (label == "VmSwap:") parseCount(fields[0], info.swapKB);
            }
        } else if (label == "Threads:") {
            const auto fields = Internal::splitFields(values);
            if (fields.size() == 1) parseCount(fields[0], info.threadCount);
        }
    }
}

bool isGone(const std::error_code& error) {
    return error == std::errc::no_such_file_or_directory || error == std::errc::no_such_process;
}

// The entry in the fd folder leads to the open file itself, also when that was
// deleted or renamed. The text of the link may name another file by now.
OpenFileType openFileType(const std::filesystem::path& entry, std::optional<uint64_t>& sizeBytes, std::error_code& ec) {
    struct statx info{};
    // With a sync, a network mount whose server is gone would block the call. On SMB, asking for the
    // size can block it as well. The kernel hands a size that it knows along with the type.
    if (::statx(AT_FDCWD, entry.c_str(), AT_STATX_DONT_SYNC, STATX_TYPE, &info) != 0) {
        ec.assign(errno, std::generic_category());
    }
    switch (info.stx_mode & S_IFMT) {
        case S_IFREG:
            if ((info.stx_mask & STATX_SIZE) != 0) sizeBytes = info.stx_size;
            return OpenFileType::file;
        case S_IFCHR:
        case S_IFBLK:
            return OpenFileType::device;
        case S_IFIFO:
            return OpenFileType::pipe;
        case S_IFSOCK:
            return OpenFileType::socket;
        default:
            return OpenFileType::other;
    }
}

// Helper to parse /proc/[pid]/io
void parseIoFile(ProcessInfo& info, std::string_view ioContent) {
    std::optional<long long> readBytes;
    std::optional<long long> writeBytes;
    for (const auto line : ioContent | std::views::split('\n')) {
        const auto fields = Internal::splitFields(std::string_view(line));
        if (fields.size() != 2 || fields[1].starts_with('-')) continue;
        if (fields[0] == "read_bytes:") readBytes = utils::parseInteger<long long>(fields[1]);
        if (fields[0] == "write_bytes:") writeBytes = utils::parseInteger<long long>(fields[1]);
    }
    if (readBytes && writeBytes) {
        info.ioReadBytes = *readBytes;
        info.ioWriteBytes = *writeBytes;
        info.ioAvailable = true;
    }
}

} // anonymous namespace

utils::Result<ProcessInfo> Internal::ProcessDirectory::readStat(std::chrono::steady_clock::time_point* sampledAt) const {
    const auto stat = readFile("stat");
    if (sampledAt != nullptr) *sampledAt = std::chrono::steady_clock::now();
    if (!stat) {
        const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
        return std::unexpected(stat.error() == std::errc::no_such_process ? notFound : stat.error());
    }
    ProcessInfo info;
    info.pid = pid;
    if (!parseStatFile(pid, *stat, info)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }
    return info;
}

utils::Result<void> Internal::ProcessDirectory::readIo(ProcessInfo& info) const {
    if (const auto io = readFile("io")) {
        parseIoFile(info, *io);
    } else if (io.error() == std::errc::no_such_process) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
    }
    return {};
}

utils::Result<ProcessInfo> ProcessAnalyzer::getProcessDetails(int pid) const {
    auto context = Internal::makeProcessRecordContext(*this);
    return Internal::readProcessDetails(procPath, pid, context);
}

utils::Result<ProcessInfo> Internal::readProcessDetails(const std::filesystem::path& procPath, int pid,
                                                       ProcessRecordContext& context) {
    const auto directory = ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());

    auto parsed = directory->readStat();
    if (!parsed) return std::unexpected(parsed.error());
    ProcessInfo& info = *parsed;

    const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    if (auto status = directory->readFile("status"); status) {
        if (isNonLeaderThread(pid, *status)) return std::unexpected(notFound);
        parseStatusFile(info, *status, context);
    } else if (status.error() == std::errc::no_such_process) {
        return std::unexpected(notFound);
    }

    if (auto cmdline = directory->readFile("cmdline", maxCmdlineBytes); cmdline) {
        while (cmdline->ends_with('\0')) cmdline->pop_back();
        std::ranges::replace(*cmdline, '\0', ' ');
        info.cmdline = std::move(*cmdline);
    } else if (cmdline.error() == std::errc::no_such_process) {
        return std::unexpected(notFound);
    }

    if (auto exe = directory->readLink("exe"); exe) {
        info.executablePath = std::move(*exe);
    } else if (exe.error() == std::errc::no_such_process) {
        return std::unexpected(notFound);
    }

    if (auto cwd = directory->readLink("cwd"); cwd) {
        info.currentWorkingDirectory = std::move(*cwd);
    } else if (cwd.error() == std::errc::no_such_process) {
        return std::unexpected(notFound);
    }

    if (const auto io = directory->readIo(info); !io) return std::unexpected(io.error());

    if (context.bootTimeUnix && context.clockTicksPerSecond > 0) {
        info.startTimeUnix = *context.bootTimeUnix + (info.startTimeTicks / context.clockTicksPerSecond);
        // A process may start just after the time captured for the scan.
        info.elapsedSeconds = std::max(0LL, context.currentTimeUnix - info.startTimeUnix);
        info.startTimeKnown = true;
    }

    return parsed;
}

// Implementation of ProcessAnalyzer::getProcessThreads
utils::Result<std::vector<ThreadInfo>> ProcessAnalyzer::getProcessThreads(int pid) const {
    const auto directory = Internal::ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());

    const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    const auto entries = Internal::listNumericDirectories(procPath / std::to_string(pid) / "task");
    if (!entries) {
        const auto stat = directory->readFile("stat");
        if (!stat) return std::unexpected(isGone(stat.error()) ? notFound : stat.error());
        return std::unexpected(entries.error());
    }

    std::vector<ThreadInfo> threads;
    for (const auto& [tid, name] : *entries) {
        const auto statContent = directory->readFile(("task/" + name + "/stat").c_str());
        if (!statContent) {
            if (isGone(statContent.error())) continue;
            return std::unexpected(statContent.error());
        }

        auto& thread = threads.emplace_back();
        thread.tid = tid;
        if (!parseStatFile(tid, *statContent, thread)) {
            return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
        }
    }
    if (threads.empty()) return std::unexpected(notFound);
    return threads;
}


// Implementation of ProcessAnalyzer::getProcessOpenFileDetails
utils::Result<std::vector<OpenFileDescriptorInfo>> ProcessAnalyzer::getProcessOpenFileDetails(int pid) const {
    const auto folder = procPath / std::to_string(pid) / "fd";
    std::vector<int> fds;
    std::error_code ec;
    // When we inspect ourselves, the directory stream has its own entry until it closes.
    for (std::filesystem::directory_iterator it(folder, ec);
         !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        if (const auto fd = utils::parseInteger<int>(it->path().filename().string())) fds.push_back(*fd);
    }
    if (ec) return std::unexpected(Internal::processDirectoryError(procPath, ec));

    // In a saved proc tree a link can dangle. Below the real /proc it leads to its file until the descriptor is closed.
    struct statfs filesystem {};
    const bool live = ::statfs(folder.c_str(), &filesystem) == 0 && filesystem.f_type == PROC_SUPER_MAGIC;

    std::vector<OpenFileDescriptorInfo> openFiles;
    openFiles.reserve(fds.size());
    for (int fd : fds) {
        const auto entry = folder / std::to_string(fd);
        OpenFileDescriptorInfo fdInfo;
        fdInfo.fd = fd;
        fdInfo.path = std::filesystem::read_symlink(entry, ec).string();
        if (isGone(ec)) continue;
        if (ec) {
            fdInfo.path = "[unknown]";
        } else if (fdInfo.path.starts_with("socket:[")) {
            fdInfo.type = OpenFileType::socket;
        } else if (fdInfo.path.starts_with("pipe:[")) {
            fdInfo.type = OpenFileType::pipe;
        } else if (fdInfo.path.starts_with("anon_inode:")) {
            fdInfo.type = OpenFileType::anonInode;
        } else {
            fdInfo.type = openFileType(entry, fdInfo.sizeBytes, ec);
            if (live && isGone(ec)) continue;
            // A saved link leads to whatever file has that name on this computer, and a namespace has no length.
            if (!live || !fdInfo.path.starts_with('/')) fdInfo.sizeBytes.reset();
        }
        openFiles.push_back(std::move(fdInfo));
    }
    return openFiles;
}

// Implementation of ProcessAnalyzer::getProcessEnvironment
utils::Result<std::vector<std::string>> ProcessAnalyzer::getProcessEnvironment(int pid) const {
    const auto directory = Internal::ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());
    const auto content = directory->readOwnFile("environ");
    if (!content) {
        // Only a raw ESRCH with a readable stat means the process has no address space.
        if (content.error() == std::make_error_code(std::errc::no_such_process)) return {};
        if (content.error() == std::errc::permission_denied) {
            // A zombie has none either, but on older kernels, such as 7.0, its file belongs to root.
            if (const auto process = directory->readStat(); process && process->state == "Z") return {};
        }
        return std::unexpected(content.error());
    }

    // /proc/[pid]/environ holds the environment as null-separated KEY=VALUE
    // entries; skip the empty trailing token after the final separator.
    return utils::split(*content, '\0', /*skipEmpty=*/true);
}

// Implementation of ProcessAnalyzer::getProcessResourceLimits
utils::Result<ResourceLimitInfo> ProcessAnalyzer::getProcessResourceLimits(int pid) const {
    auto content = Internal::readProcessFile(procPath, pid, "limits");
    if (!content) return std::unexpected(content.error());

    // /proc/<pid>/limits uses fixed column widths: %-25s %-20s %-20s %-10s
    constexpr std::size_t softOffset = 26;
    constexpr std::size_t hardOffset = 47;
    constexpr std::size_t unitsOffset = 68;
    constexpr std::size_t nameWidth = 25;
    constexpr std::size_t fieldWidth = 20;

    const auto isLimit = [](std::string_view value) {
        return value == "unlimited" || utils::parseInteger<uint64_t>(value, parseIntegerBase);
    };
    const auto parsingError = std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));

    ResourceLimitInfo info;
    std::istringstream iss{*content};
    std::string line;
    std::getline(iss, line); // skip header
    while (std::getline(iss, line)) {
        if (line.size() <= hardOffset) return parsingError;
        ResourceLimit rl;
        rl.resource = utils::trim(line.substr(0, nameWidth));
        rl.softLimit = utils::trim(line.substr(softOffset, fieldWidth));
        rl.hardLimit = utils::trim(line.substr(hardOffset, fieldWidth));
        rl.units = utils::trim(line.size() > unitsOffset ? line.substr(unitsOffset) : "");
        if (rl.resource.empty() || !isLimit(rl.softLimit) || !isLimit(rl.hardLimit)) return parsingError;
        info.limits.push_back(std::move(rl));
    }
    return info;
}

// Implementation of ProcessAnalyzer::getProcessCgroupInfo
utils::Result<CgroupInfo> ProcessAnalyzer::getProcessCgroupInfo(int pid) const {
    auto content = Internal::readProcessFile(procPath, pid, "cgroup");
    if (!content) return std::unexpected(content.error());

    CgroupInfo info;
    std::istringstream iss{*content};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.empty()) continue;
        // Format: <id>:<controllers>:<path>
        auto firstColon = line.find(':');
        if (firstColon == std::string::npos) continue;
        auto secondColon = line.find(':', firstColon + 1);
        if (secondColon == std::string::npos) continue;

        auto idVal = utils::parseInteger<int>(line.substr(0, firstColon), parseIntegerBase);
        if (!idVal) continue;

        CgroupEntry entry;
        entry.id = *idVal;
        entry.controllers = line.substr(firstColon + 1, secondColon - firstColon - 1);
        entry.path = line.substr(secondColon + 1);
        info.entries.push_back(std::move(entry));
    }
    return info;
}

// Implementation of ProcessAnalyzer::getProcessMemoryMaps
utils::Result<std::vector<MemoryMapInfo>> ProcessAnalyzer::getProcessMemoryMaps(int pid) const {
    auto content = Internal::readProcessFile(procPath, pid, "maps");
    if (!content) return std::unexpected(content.error());

    constexpr int hexBase = 16;
    constexpr int decBase = 10;
    const auto parsingError = std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));

    std::vector<MemoryMapInfo> maps;
    std::istringstream iss{std::move(*content)};
    std::string line;
    while (std::getline(iss, line)) {
        // Each line: "<start>-<end> <perms> <offset> <dev> <inode>[ <pathname>]"
        std::istringstream ls(line);
        std::string addressRange;
        std::string perms;
        std::string offsetStr;
        std::string dev;
        std::string inodeStr;
        if (!(ls >> addressRange >> perms >> offsetStr >> dev >> inodeStr)) {
            return parsingError;
        }

        auto dashPos = addressRange.find('-');
        if (dashPos == std::string::npos) {
            return parsingError;
        }
        auto startVal = utils::parseInteger<uint64_t>(addressRange.substr(0, dashPos), hexBase);
        auto endVal = utils::parseInteger<uint64_t>(addressRange.substr(dashPos + 1), hexBase);
        auto offset = utils::parseInteger<uint64_t>(offsetStr, hexBase);
        auto inode = utils::parseInteger<uint64_t>(inodeStr, decBase);
        if (!startVal || !endVal || *startVal > *endVal || !offset || !inode) {
            return parsingError;
        }

        MemoryMapInfo info;
        info.startAddress = *startVal;
        info.endAddress = *endVal;
        info.permissions = perms;
        info.offset = *offset;
        info.device = dev;
        info.inode = *inode;

        // The remainder of the line is the (optional) pathname or pseudo-path.
        // A file name may end with a blank.
        std::getline(ls >> std::ws, info.pathname);

        maps.push_back(info);
    }
    return maps;
}

} // namespace process_analyzer
