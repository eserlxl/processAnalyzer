// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/process_model.h"
#include "utils/types.h"
#include "utils/string.h"
#include "utils/time.h"
#include "analyzer/internal/helpers.h"

#include <sstream>
#include <string>
#include <vector>
#include <filesystem>
#include <unistd.h>
#include <algorithm>
#include <utility>

namespace {

constexpr int kilobyteSize = 1024;
constexpr int parseIntegerBase = 10;
// Fields to skip after state (field 3) to reach utime (field 14):
// ppid, pgrp, session, tty_nr, tpgid, flags, minflt, cminflt, majflt, cmajflt
constexpr int threadStatSkipFields = 10;

// Helper to parse /proc/[pid]/stat
// See man proc(5) for format details
utils::Result<ProcessInfo> parseStatFile(pid_t pid, std::string_view statContent) {
    ProcessInfo info;
    info.pid = pid;

    std::istringstream iss{std::string(statContent)};
    
    // Read pid
    iss >> info.pid;
    if (iss.fail() || info.pid != pid) { // Basic validation
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }

    // Read comm (process name), which can contain spaces and is enclosed in parentheses
    size_t startParen = statContent.find('(');
    size_t endParen = statContent.rfind(')');
    if (startParen == std::string::npos || endParen == std::string::npos || endParen < startParen) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }
    info.name = statContent.substr(startParen + 1, endParen - startParen - 1);

    // Skip to after the closing parenthesis
    iss.seekg(static_cast<std::streamoff>(endParen + 1));

    // Read remaining fields
    char stateChar;
    long pgrpL;
    long sessionL;
    long ttyNrL;
    long tpgidL;
    unsigned long flagsUl;
    unsigned long minfltUl;
    unsigned long cminfltUl;
    unsigned long majfltUl;
    unsigned long cmajfltUl;
    unsigned long cutimeUl;
    unsigned long cstimeUl;
    long itrealvalueL;
    unsigned long vsizeUl;
    long rssL; // in pages

    // Reading a number that does not fit its field fails.
    if (!(iss >> stateChar >> info.ppid >> pgrpL >> sessionL >> ttyNrL >> tpgidL
              >> flagsUl >> minfltUl >> cminfltUl >> majfltUl >> cmajfltUl
              >> info.cpuUserTimeTicks >> info.cpuKernelTimeTicks >> cutimeUl >> cstimeUl
              >> info.priority >> info.nice >> info.threadCount >> itrealvalueL
              >> info.startTimeTicks >> vsizeUl >> rssL)) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }

    info.state = std::string(1, stateChar);
    info.virtualMemory = static_cast<long long>(vsizeUl) / kilobyteSize; // Convert bytes to KB
    info.residentMemory = rssL * (sysconf(_SC_PAGESIZE) / kilobyteSize); // Convert pages to KB

    return info;
}

// Helper to parse /proc/[pid]/status
// Provides uid and some memory info more clearly
void parseStatusFile(ProcessInfo& info, std::string_view statusContent, Internal::ProcessRecordContext& context) {
    std::istringstream iss{std::string(statusContent)};
    std::string line;
    while (std::getline(iss, line)) {
        if (line.starts_with("Uid:")) {
            std::istringstream lineStream(line);
            std::string label;
            uid_t ruid;
            uid_t euid;
            uid_t suid;
            uid_t fsuid;
            lineStream >> label >> ruid >> euid >> suid >> fsuid;
            if (!lineStream.fail()) {
                info.uid = ruid;
                info.uidKnown = true;
                info.username = context.userName(ruid);
            }
        } else if (line.starts_with("VmSize:")) {
            std::istringstream lineStream(line);
            std::string label;
            std::string unit;
            long long value;
            lineStream >> label >> value >> unit;
            if (!lineStream.fail() && unit == "kB") {
                info.virtualMemory = value;
            }
        } else if (line.starts_with("VmRSS:")) {
            std::istringstream lineStream(line);
            std::string label;
            std::string unit;
            long long value;
            lineStream >> label >> value >> unit;
            if (!lineStream.fail() && unit == "kB") {
                info.residentMemory = value;
            }
        } else if (line.starts_with("Threads:")) {
            std::istringstream lineStream(line);
            std::string label;
            long value;
            lineStream >> label >> value;
            if (!lineStream.fail()) {
                info.threadCount = value;
            }
        }
        // Add more parsing for other fields as needed, e.g., Cpus_allowed_list, Mems_allowed_list, etc.
    }
}

// The entry in the fd folder leads to the open file itself, also when that was
// deleted or renamed. The text of the link may name another file by now.
OpenFileType openFileType(const std::filesystem::path& entry, std::error_code& ec) {
    auto status = std::filesystem::status(entry, ec);
    if (status.type() == std::filesystem::file_type::not_found) {
        // A dangling link in a saved proc tree still has an fd entry. A closed descriptor has none.
        status = std::filesystem::symlink_status(entry, ec);
    }
    switch (status.type()) {
        case std::filesystem::file_type::regular:
            return OpenFileType::file;
        case std::filesystem::file_type::character:
        case std::filesystem::file_type::block:
            return OpenFileType::device;
        case std::filesystem::file_type::fifo:
            return OpenFileType::pipe;
        case std::filesystem::file_type::socket:
            return OpenFileType::socket;
        default:
            return OpenFileType::other;
    }
}

// Helper to parse /proc/[pid]/io
void parseIoFile(ProcessInfo& info, std::string_view ioContent) {
    std::optional<long long> readBytes;
    std::optional<long long> writeBytes;
    std::istringstream iss{std::string(ioContent)};
    std::string label;
    long long value = 0;
    while (iss >> label >> value) {
        if (label == "read_bytes:") readBytes = value;
        if (label == "write_bytes:") writeBytes = value;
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
    return parseStatFile(pid, *stat);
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
    auto context = makeProcessRecordContext();
    return readProcessDetails(pid, context);
}

utils::Result<ProcessInfo> ProcessAnalyzer::readProcessDetails(int pid, Internal::ProcessRecordContext& context) const {
    const auto directory = Internal::ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());

    auto parsed = directory->readStat();
    if (!parsed) return std::unexpected(parsed.error());
    ProcessInfo& info = *parsed;

    const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    if (auto status = directory->readFile("status"); status) {
        if (Internal::isNonLeaderThread(pid, *status)) return std::unexpected(notFound);
        parseStatusFile(info, *status, context);
    } else if (status.error() == std::errc::no_such_process) {
        return std::unexpected(notFound);
    }

    if (auto cmdline = directory->readFile("cmdline"); cmdline) {
        if (!cmdline->empty() && cmdline->back() == '\0') cmdline->pop_back();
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
        const auto elapsed = std::max(0LL, context.currentTimeUnix - info.startTimeUnix);
        info.elapsedTime = utils::formatElapsedTime(elapsed).value_or("N/A");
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
    if (!entries) return std::unexpected(directory->readFile("stat") ? entries.error() : notFound);

    std::vector<ThreadInfo> threads;
    for (const auto& [tid, name] : *entries) {
        const auto statContent = directory->readFile(("task/" + name + "/stat").c_str());
        // A thread that has exited is no longer part of the process.
        if (!statContent && (statContent.error() == std::errc::no_such_process ||
                             statContent.error() == std::errc::no_such_file_or_directory)) continue;

        ThreadInfo threadInfo;
        threadInfo.tid = tid;
        if (statContent) {
            std::istringstream iss(*statContent);
            std::string token;

            // Skip pid
            iss >> token;

            // Read comm (thread name)
            size_t startParen = statContent->find('(');
            size_t endParen = statContent->rfind(')');
            bool commWellFormed = startParen != std::string::npos &&
                                  endParen != std::string::npos && endParen > startParen;
            if (commWellFormed) {
                threadInfo.name = statContent->substr(startParen + 1, endParen - startParen - 1);
            } else {
                threadInfo.name = "Unknown";
            }

            // Only parse the post-comm fields when the comm parens are well formed.
            // Otherwise endParen is std::string::npos and seekg(endParen + 1) wraps to
            // seekg(0), rewinding the stream so a pid digit is read as the thread state.
            if (commWellFormed) {
                iss.seekg(static_cast<std::streamoff>(endParen + 1));

                char stateChar;
                unsigned long utimeUl;
                unsigned long stimeUl;
                if (iss >> stateChar) {
                    threadInfo.state = std::string(1, stateChar);
                }
                // Skip fields 4–13 (ppid through cmajflt) to reach utime (field 14).
                for (int i = 0; i < threadStatSkipFields; ++i) iss >> token;
                if (iss >> utimeUl >> stimeUl) {
                    threadInfo.cpuUserTimeTicks = static_cast<long long>(utimeUl);
                    threadInfo.cpuKernelTimeTicks = static_cast<long long>(stimeUl);
                }
            }
        }
        threads.push_back(std::move(threadInfo));
    }
    if (threads.empty()) return std::unexpected(notFound);
    return threads;
}


// Implementation of ProcessAnalyzer::getProcessOpenFileDetails
utils::Result<std::vector<OpenFileDescriptorInfo>> ProcessAnalyzer::getProcessOpenFileDetails(int pid) const {
    std::vector<OpenFileDescriptorInfo> openFiles;
    std::error_code ec;
    std::filesystem::directory_iterator it(procPath / std::to_string(pid) / "fd", ec);
    for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
        const auto& entry = *it;
        std::string fdStr = entry.path().filename().string();
        auto fdOpt = utils::parseInteger<int>(fdStr, parseIntegerBase);
        if (!fdOpt) continue;

        OpenFileDescriptorInfo fdInfo;
        fdInfo.fd = *fdOpt;

        std::error_code readEc;
        auto linkTarget = std::filesystem::read_symlink(entry.path(), readEc);
        if (!readEc) {
            fdInfo.path = linkTarget.string();

            if (fdInfo.path.starts_with("socket:[")) {
                fdInfo.type = OpenFileType::socket;
            } else if (fdInfo.path.starts_with("pipe:[")) {
                fdInfo.type = OpenFileType::pipe;
            } else if (fdInfo.path.starts_with("anon_inode:")) {
                fdInfo.type = OpenFileType::anonInode;
            } else {
                fdInfo.type = openFileType(entry.path(), readEc);
            }
        } else {
            fdInfo.path = "[unknown]";
            fdInfo.type = OpenFileType::unknown;
        }
        if (readEc == std::errc::no_such_file_or_directory || readEc == std::errc::no_such_process) continue;
        openFiles.push_back(std::move(fdInfo));
    }
    if (ec) {
        return std::unexpected(Internal::directoryError(ec, utils::UtilsError::analyzerProcessNotFound));
    }
    return openFiles;
}

// Implementation of ProcessAnalyzer::getProcessEnvironment
utils::Result<std::vector<std::string>> ProcessAnalyzer::getProcessEnvironment(int pid) const {
    const auto content = Internal::readProcessFile(procPath, pid, "environ");
    if (!content) {
        // Only a raw ESRCH with a readable stat means the process has no address space.
        if (content.error() == std::make_error_code(std::errc::no_such_process)) return {};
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
