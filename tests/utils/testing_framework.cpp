// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "testing_framework.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unistd.h>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr size_t maxTempLabelLength = 64;

[[noreturn]] void throwFixtureError(const char* action, const fs::path& path, const std::string& detail = {}) {
    std::string message = std::string("MockProc: failed to ") + action + " '" + path.string() + "'";
    if (!detail.empty()) {
        message += ": " + detail;
    }
    throw std::runtime_error(message);
}

std::string sanitizeTempLabel(const std::string& raw, const std::string& fallback) {
    std::string label;
    label.reserve(std::min(raw.size(), maxTempLabelLength));
    bool prevUnderscore = true;
    for (unsigned char ch : raw) {
        if (label.size() >= maxTempLabelLength) {
            break;
        }
        if (std::isalnum(ch) != 0 || ch == '-') {
            label.push_back(static_cast<char>(ch));
            prevUnderscore = false;
        } else if (!prevUnderscore) {
            label.push_back('_');
            prevUnderscore = true;
        }
    }
    while (!label.empty() && label.back() == '_') {
        label.pop_back();
    }
    return label.empty() ? fallback : label;
}

fs::path createUniqueTempDir(const std::string& label, const std::string& fallback) {
    const std::string cleanLabel = sanitizeTempLabel(label, fallback);
    std::string tmpl = (fs::temp_directory_path() / ("pa_" + cleanLabel + "_XXXXXX")).string();
    char* created = ::mkdtemp(tmpl.data());
    if (created == nullptr) {
        const int err = errno;
        throwFixtureError("create temporary directory", tmpl,
                          std::error_code(err, std::generic_category()).message());
    }
    return {created};
}

void restoreDirectoryPermissions(const fs::path& rootDir) {
    std::error_code ec;
    const auto rootStatus = fs::symlink_status(rootDir, ec);
    if (ec || !fs::is_directory(rootStatus)) {
        return;
    }
    std::vector<fs::path> stack;
    stack.push_back(rootDir);
    while (!stack.empty()) {
        fs::path current = std::move(stack.back());
        stack.pop_back();

        ec.clear();
        fs::permissions(current, fs::perms::owner_all, fs::perm_options::add, ec);

        ec.clear();
        for (auto it = fs::directory_iterator(current, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
            std::error_code statusEc;
            const auto entryStatus = it->symlink_status(statusEc);
            if (!statusEc && fs::is_directory(entryStatus)) {
                stack.push_back(it->path());
            }
        }
    }
}

void removeTreeWithPermissions(const fs::path& targetDir) {
    if (targetDir.empty()) {
        return;
    }
    std::error_code ec;
    if (fs::symlink_status(targetDir, ec).type() == fs::file_type::not_found) {
        return;
    }
    restoreDirectoryPermissions(targetDir);
    ec.clear();
    fs::remove_all(targetDir, ec);
    if (ec) {
        std::cerr << "MockProc: Failed to clean up directory '" << targetDir.string()
                  << "'. Error: " << ec.message() << '\n';
    }
}

void ensureDirectory(const fs::path& dirPath) {
    if (dirPath.empty()) {
        return;
    }
    std::error_code ec;
    fs::create_directories(dirPath, ec);
    if (ec) {
        throwFixtureError("create directory", dirPath, ec.message());
    }
    std::error_code statusEc;
    if (!fs::is_directory(dirPath, statusEc) || statusEc) {
        throwFixtureError("create directory", dirPath,
                          statusEc ? statusEc.message() : "path exists and is not a directory");
    }
}

void writeFileChecked(const fs::path& fullPath, const std::string& content) {
    ensureDirectory(fullPath.parent_path());
    std::ofstream out(fullPath, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        const int err = errno;
        throwFixtureError("open file", fullPath,
                          err != 0 ? std::error_code(err, std::generic_category()).message() : std::string{});
    }
    if (!content.empty()) {
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
    out.flush();
    out.close();
    if (!out) {
        const int err = errno;
        throwFixtureError("write file", fullPath,
                          err != 0 ? std::error_code(err, std::generic_category()).message() : std::string{});
    }
}

std::string currentTestLabel(const std::string& fallback) {
    if (const auto* testInfo = ::testing::UnitTest::GetInstance()->current_test_info(); testInfo != nullptr) {
        return std::string(testInfo->test_suite_name()) + "_" + testInfo->name();
    }
    return fallback;
}

} // namespace

constexpr int flagsWidth = 16;
constexpr int addressPartWidth = 16;
constexpr int procStatPrecision = 6;

// Constants for /proc/net/dev formatting
constexpr int netDevInterfaceWidth = 7;
constexpr int netDevRxBytesWidth = 7;
constexpr int netDevRxPacketsWidth = 8;
constexpr int netDevRxErrsWidth = 5;
constexpr int netDevRxDropWidth = 5;
constexpr int netDevRxFifoWidth = 5;
constexpr int netDevRxFrameWidth = 6;
constexpr int netDevRxCompressedWidth = 11;
constexpr int netDevRxMulticastWidth = 10;
constexpr int netDevTxBytesWidth = 9;
constexpr int netDevTxPacketsWidth = 8;
constexpr int netDevTxErrsWidth = 5;
constexpr int netDevTxDropWidth = 5;
constexpr int netDevTxFifoWidth = 5;
constexpr int netDevTxCollsWidth = 6;
constexpr int netDevTxCarrierWidth = 8;
constexpr int netDevTxCompressedWidth = 11;

MockProc::MockProc(const std::string& basePath)
    : root(createUniqueTempDir(basePath, "mock_proc")) {
}

MockProc::~MockProc() {
    try {
        removeTreeWithPermissions(root);
    } catch (...) { // NOLINT(bugprone-empty-catch)
        // Destructors must not throw.
    }
}

std::string MockProc::getPath() const {
    return root.string();
}

void MockProc::createProcFile(int pid, const std::string& filename, const std::string& content) {
    createFileAt(fs::path(std::to_string(pid)) / filename, content);
}

void MockProc::createFileAt(const std::filesystem::path& relativePath, const std::string& content) {
    writeFileChecked(root / relativePath, content);
}

void MockProc::createDirectoryAt(const std::filesystem::path& relativePath) {
    ensureDirectory(root / relativePath);
}

void MockProc::createSymlinkAt(const std::filesystem::path& relativeLinkPath, const std::filesystem::path& targetPath) {
    if (relativeLinkPath.empty()) {
        throwFixtureError("create symlink", root, "empty link path");
    }
    const fs::path fullLinkPath = root / relativeLinkPath;
    ensureDirectory(fullLinkPath.parent_path());

    std::error_code ec;
    const auto status = fs::symlink_status(fullLinkPath, ec);
    if (ec && status.type() != fs::file_type::not_found) {
        throwFixtureError("inspect symlink path", fullLinkPath, ec.message());
    }
    if (status.type() != fs::file_type::not_found) {
        ec.clear();
        fs::remove(fullLinkPath, ec);
        if (ec) {
            throwFixtureError("remove existing entry", fullLinkPath, ec.message());
        }
    }

    ec.clear();
    fs::create_symlink(targetPath, fullLinkPath, ec);
    if (ec) {
        throwFixtureError("create symlink", fullLinkPath, ec.message());
    }
}

void MockProc::createCmdline(int pid, const std::vector<std::string>& args) {
    std::string content;
    for (size_t i = 0; i < args.size(); ++i) {
        content += args[i];
        if (i < args.size() - 1) {
            content.push_back('\0');
        }
    }
    createProcFile(pid, "cmdline", content);
}

void MockProc::createStatus(int pid, const std::map<std::string, std::string>& data) {
    std::string content;
    for (const auto& pair : data) {
        content += pair.first + ": " + pair.second + '\n';
    }
    createProcFile(pid, "status", content);
}

void MockProc::createEnviron(int pid, const std::map<std::string, std::string>& envVars) {
    std::string content;
    bool first = true;
    for (const auto& pair : envVars) {
        if (!first) {
            content.push_back('\0');
        }
        content += pair.first + "=" + pair.second;
        first = false;
    }
    createProcFile(pid, "environ", content);
}

void MockProc::createFdDir(int pid, const std::vector<std::pair<int, std::string>>& fds) {
    const fs::path fdRelPath = fs::path(std::to_string(pid)) / "fd";
    createDirectoryAt(fdRelPath);
    for (const auto& fdPair : fds) {
        createSymlinkAt(fdRelPath / std::to_string(fdPair.first), fdPair.second);
    }
}

void MockProc::createComm(int pid, const std::string& commName) {
    createProcFile(pid, "comm", commName + "\n");
}

std::string MockProc::ProcMapEntry::toString() const {
    std::stringstream ss;
    ss << addressRange << " "
       << perms << " "
       << std::hex << std::setfill('0') << std::setw(addressPartWidth) << offset << " "
       << dev << " "
       << std::dec << inode;
    if (!pathname.empty()) {
        ss << " " << pathname.string();
    }
    return ss.str();
}

std::string MockProc::ProcIoStats::toString() const {
    std::stringstream ss;
    ss << "rchar: " << rchar << '\n';
    ss << "wchar: " << wchar << '\n';
    ss << "syscr: " << syscr << '\n';
    ss << "syscw: " << syscw << '\n';
    ss << "read_bytes: " << readBytes << '\n';
    ss << "write_bytes: " << writeBytes << '\n';
    ss << "cancelled_write_bytes: " << cancelledWriteBytes << '\n';
    return ss.str();
}

std::string MockProc::ProcStatData::toString() const {
    std::stringstream ss;
    ss << pid << " (" << comm << ") "
       << state << " "
       << ppid << " " << pgrp << " " << session << " " << tty_nr << " " << tpgid << " "
       << std::hex << std::setfill('0') << std::setw(flagsWidth) << flags << " "
       << std::dec << std::setfill('0')
       << minflt << " " << cminflt << " " << majflt << " " << cmajflt << " "
       << utime << " " << stime << " "
       << cutime << " " << cstime << " "
       << priority << " " << nice << " "
       << num_threads << " "
       // itrealvalue: The time the process was waiting for the CPU to become free (float).
       // Formatting as fixed precision float for consistency.
       << std::fixed << std::setprecision(procStatPrecision) << itrealvalue << " "
       << starttime << " " << vsize << " " << rss << " " << rsslim << " "
       << startcode << " " << endcode << " " << startstack << " "
       << kstkesp << " " << kstkeip << " "
       << signal << " " << blocked << " " << sigignore << " " << sigcatch << " "
       // wchan: The address of the kernel function in which the process is sleeping.
       // Printing as hex, as it's typically a memory address. Empty if not sleeping.
       << std::hex << std::setfill('0') << wchan << " " << std::dec << std::setfill('0')
       << nswap << " " << cnswap << " "
       << exit_signal << " " << processor << " "
       << rt_priority << " " << policy << " "
       << delayacct_blkio_ticks << " "
       << guest_time << " " << cguest_time << " "
       << start_data << " " << end_data << " " << start_brk << " "
       << arg_start << " " << arg_end << " " << env_start << " " << env_end << " "
       << std::dec << exit_code;
    return ss.str();
}

std::string MockProc::MeminfoData::toString() const {
    std::stringstream ss;
    ss << "MemTotal:       " << memTotalKb << " kB\n";
    ss << "MemFree:        " << memFreeKb << " kB\n";
    ss << "MemAvailable:   " << memAvailableKb << " kB\n";
    ss << "Buffers:        " << buffersKb << " kB\n";
    ss << "Cached:         " << cachedKb << " kB\n";
    ss << "SwapTotal:      " << swapTotalKb << " kB\n";
    ss << "SwapFree:       " << swapFreeKb << " kB\n";
    return ss.str();
}

std::string MockProc::CpuinfoData::toString() const {
    std::stringstream ss;
    ss << "processor\t: " << processorId << '\n';
    ss << "vendor_id\t: " << vendorId << '\n';
    ss << "model name\t: " << modelName << '\n';
    ss << "cpu MHz\t\t: " << std::fixed << std::setprecision(3) << cpuMhz << '\n';
    ss << "siblings\t: " << siblings << '\n';
    ss << "cpu cores\t: " << cpuCores << '\n';
    ss << '\n';
    return ss.str();
}

std::string MockProc::SystemStatData::toString() const {
    std::stringstream ss;
    ss << user << " " << nice << " " << system << " " << idle << " "
       << iowait << " " << irq << " " << softirq << " " << steal << " "
       << guest << " " << guestNice;
    return ss.str();
}

std::string MockProc::NetDevStats::toString() const {
    std::stringstream ss;
    ss << "   " << std::left << std::setw(netDevInterfaceWidth) << (interface + ":") << std::right
       << std::setw(netDevRxBytesWidth) << rx_bytes
       << std::setw(netDevRxPacketsWidth) << rx_packets
       << std::setw(netDevRxErrsWidth) << rx_errs
       << std::setw(netDevRxDropWidth) << rx_drop
       << std::setw(netDevRxFifoWidth) << fifo_rx // Use member for RX FIFO
       << std::setw(netDevRxFrameWidth) << frame_rx // Use member for RX frame
       << std::setw(netDevRxCompressedWidth) << compressed_rx // Use member for RX compressed
       << std::setw(netDevRxMulticastWidth) << multicast_rx // Use member for RX multicast
       << std::setw(netDevTxBytesWidth) << tx_bytes
       << std::setw(netDevTxPacketsWidth) << tx_packets
       << std::setw(netDevTxErrsWidth) << tx_errs
       << std::setw(netDevTxDropWidth) << tx_drop
       << std::setw(netDevTxFifoWidth) << fifo_tx // Use member for TX FIFO
       << std::setw(netDevTxCollsWidth) << colls_tx // Use member for TX collisions
       << std::setw(netDevTxCarrierWidth) << carrier_tx // Use member for TX carrier
       << std::setw(netDevTxCompressedWidth) << compressed_tx; // Use member for TX compressed
    return ss.str();
}

void MockProc::createStat(int pid, const ProcStatData& data) {
    createProcFile(pid, "stat", data.toString());
}


void MockProc::createIo(int pid, const ProcIoStats& stats) {
    createProcFile(pid, "io", stats.toString());
}

void MockProc::createMaps(int pid, const std::vector<ProcMapEntry>& entries) {
    std::string content;
    for (const auto& entry : entries) {
        content += entry.toString() + '\n';
    }
    createProcFile(pid, "maps", content);
}

void MockProc::createMeminfo(const MeminfoData& data) {
    createFileAt("meminfo", data.toString());
}

void MockProc::createCpuinfo(const std::vector<CpuinfoData>& cores) {
    std::string content;
    for (const auto& core : cores) {
        content += core.toString();
    }
    createFileAt("cpuinfo", content);
}

void MockProc::createSystemStat(const SystemStatData& data) {
    std::stringstream ss;
    ss << "cpu  " << data.toString() << "\n";
    ss << "processes " << data.processes << "\n";
    ss << "ctxt " << data.ctxt << "\n";
    createFileAt("stat", ss.str());
}

void MockProc::createSystemStat(const std::vector<SystemStatData>& perCpuData) {
    std::stringstream ss;
    if (!perCpuData.empty()) {
        ss << "cpu  " << perCpuData[0].toString() << "\n";
        for (size_t i = 1; i < perCpuData.size(); ++i) {
            ss << "cpu" << (i - 1) << " " << perCpuData[i].toString() << "\n";
        }
        ss << "ctxt " << perCpuData[0].ctxt << "\n";
        ss << "btime " << perCpuData[0].btime << "\n";
        ss << "processes " << perCpuData[0].processes << "\n";
    } else {
        // Handle empty vector case by creating a default stat file
        SystemStatData defaultData;
        ss << "cpu  " << defaultData.toString() << "\n";
        ss << "processes " << defaultData.processes << "\n";
        ss << "ctxt " << defaultData.ctxt << "\n";
    }
    createFileAt("stat", ss.str());
}

void MockProc::createUptime(double uptimeSeconds, double idleSeconds) {
    std::stringstream ss;
    ss << std::fixed << std::setprecision(2) << uptimeSeconds << " "
       << std::fixed << std::setprecision(2) << idleSeconds << "\n";
    createFileAt("uptime", ss.str());
}

void MockProc::createVersion(const std::string& versionString) {
    createFileAt("version", versionString + "\n");
}

void MockProc::createNetDev(const std::vector<NetDevStats>& devices) {
    std::stringstream ss;
    ss << "Inter-|   Receive                                                |  Transmit\n";
    ss << " face |bytes    packets errs drop fifo frame compressed multicast|bytes    packets errs drop fifo colls carrier compressed\n";
    for (const auto& dev : devices) {
        ss << dev.toString() << "\n";
    }
    createFileAt("net/dev", ss.str());
}

void MockProc::addThread(int parentPid, int threadId, const AddThreadOptions& options) {
    const fs::path taskRelPath = fs::path(std::to_string(parentPid)) / "task" / std::to_string(threadId);
    createDirectoryAt(taskRelPath);

    const fs::path threadRelPath = fs::path(std::to_string(threadId));
    createDirectoryAt(threadRelPath);

    ProcStatData stat = options.statData;
    if (options.populateDefaultStat) {
        if (stat.pid == 0) stat.pid = threadId;
        if (stat.comm.empty() && !options.name.empty()) stat.comm = options.name;
        if (stat.ppid == 0) stat.ppid = parentPid;
        if (stat.state == '\0') stat.state = 'R';
    }

    const std::string statContent = stat.toString();
    createFileAt(taskRelPath / "stat", statContent);
    createFileAt(threadRelPath / "stat", statContent);

    auto createLinkToParent = [&](const std::string& name) {
        const fs::path target = fs::path("..") / std::to_string(parentPid) / name;
        if (threadId != parentPid) {
            createSymlinkAt(threadRelPath / name, target);
        }
        createSymlinkAt(taskRelPath / name, target);
    };

    createLinkToParent("exe");
    createLinkToParent("cwd");
    createLinkToParent("root");
    createLinkToParent("maps");
    createLinkToParent("environ");

    if (!options.name.empty()) {
        createFileAt(taskRelPath / "comm", options.name + "\n");
        createFileAt(threadRelPath / "comm", options.name + "\n");
    }
}

void MockProc::addProcess(int pid, const AddProcessOptions& options) {
    createDirectoryAt(std::to_string(pid));

    std::map<std::string, std::string> statusData;
    statusData["Name"] = options.name;
    statusData["Pid"] = std::to_string(pid);
    if (options.ppid != -1) {
        statusData["PPid"] = std::to_string(options.ppid);
    } else if (options.statData.pid != 0 || options.populateDefaultStat) {
        statusData["PPid"] = std::to_string(options.statData.ppid);
    }
    if (options.statData.pid != 0 || options.populateDefaultStat) {
        statusData["State"] = std::string(1, options.statData.state);
        statusData["Tgid"] = std::to_string(pid);
    }
    for (const auto& pair : options.statusExtra) {
        statusData[pair.first] = pair.second;
    }
    createStatus(pid, statusData);

    if (!options.cmdlineArgs.empty()) {
        createCmdline(pid, options.cmdlineArgs);
    } else if (!options.name.empty()) {
        createCmdline(pid, {options.name});
    } else {
        createCmdline(pid, {});
    }

    if (!options.exePath.empty()) createSymlinkAt(std::to_string(pid) + "/exe", options.exePath);
    if (!options.cwdPath.empty()) createSymlinkAt(std::to_string(pid) + "/cwd", options.cwdPath);
    if (!options.rootPath.empty()) createSymlinkAt(std::to_string(pid) + "/root", options.rootPath);

    if (!options.environVars.empty()) createEnviron(pid, options.environVars);
    if (!options.fds.empty()) createFdDir(pid, options.fds);
    
    if (!options.name.empty()) createComm(pid, options.name);

    if (options.ioStats.rchar != 0 || options.ioStats.wchar != 0 || options.ioStats.syscr != 0 ||
        options.ioStats.syscw != 0 || options.ioStats.readBytes != 0 || options.ioStats.writeBytes != 0 ||
        options.ioStats.cancelledWriteBytes != 0) {
        createIo(pid, options.ioStats);
    }

    bool shouldCreateStat = (options.statData.pid != 0) || options.populateDefaultStat;
    if (shouldCreateStat) {
        ProcStatData statToCreate = options.statData;
        if (options.populateDefaultStat) {
            if (statToCreate.pid == 0) statToCreate.pid = pid;
            if (statToCreate.comm.empty() && !options.name.empty()) statToCreate.comm = options.name;
            if (statToCreate.ppid == 0) statToCreate.ppid = 1; // Default PPID to 1 if not specified and populating defaults
            if (statToCreate.state == '\0') statToCreate.state = 'R';
        }
        if (options.ppid != -1) {
            statToCreate.ppid = options.ppid;
        }
        createStat(pid, statToCreate);
    }

    if (!options.maps.empty()) {
        createMaps(pid, options.maps);
    }
}

ProcessBuilder MockProc::buildProcess(int pid) {
    return {*this, pid};
}

ProcessBuilder::ProcessBuilder(MockProc& mockProc, int pid) : mockProc_(mockProc), pid_(pid) {
    options_.populateDefaultStat = true;
}

ProcessBuilder& ProcessBuilder::withName(const std::string& name) {
    options_.name = name;
    return *this;
}
ProcessBuilder& ProcessBuilder::withCmdline(const std::vector<std::string>& args) {
    options_.cmdlineArgs = args;
    return *this;
}
ProcessBuilder& ProcessBuilder::withParent(int ppid) {
    options_.ppid = ppid;
    return *this;
}
ProcessBuilder& ProcessBuilder::withExe(const fs::path& exePath) {
    options_.exePath = exePath;
    return *this;
}
ProcessBuilder& ProcessBuilder::withCwd(const fs::path& cwdPath) {
    options_.cwdPath = cwdPath;
    return *this;
}
ProcessBuilder& ProcessBuilder::withRoot(const fs::path& rootPath) {
    options_.rootPath = rootPath;
    return *this;
}
ProcessBuilder& ProcessBuilder::withEnviron(const std::map<std::string, std::string>& envVars) {
    options_.environVars = envVars;
    return *this;
}
ProcessBuilder& ProcessBuilder::withFd(int fd, const std::string& target) {
    options_.fds.emplace_back(fd, target);
    return *this;
}
ProcessBuilder& ProcessBuilder::withIoStats(const MockProc::ProcIoStats& stats) {
    options_.ioStats = stats;
    return *this;
}
ProcessBuilder& ProcessBuilder::withStat(const MockProc::ProcStatData& data) {
    options_.statData = data;
    return *this;
}
ProcessBuilder& ProcessBuilder::withStatusField(const std::string& key, const std::string& value) {
    options_.statusExtra[key] = value;
    return *this;
}
ProcessBuilder& ProcessBuilder::withMap(const MockProc::ProcMapEntry& mapEntry) {
    options_.maps.push_back(mapEntry);
    return *this;
}
ProcessBuilder& ProcessBuilder::withMaps(const std::vector<MockProc::ProcMapEntry>& mapEntries) {
    options_.maps = mapEntries;
    return *this;
}
void ProcessBuilder::create() {
    mockProc_.addProcess(pid_, options_);
}

void MockProcTest::SetUp() {
    mockProc = std::make_unique<MockProc>(currentTestLabel("mock_proc"));
    mockRootPath = mockProc->getPath();
}

void MockProcTest::TearDown() {
    mockProc.reset();
}

void TempDirTest::SetUp() {
    testDir = createUniqueTempDir(currentTestLabel("temp_dir"), "temp_dir");
}

void TempDirTest::TearDown() {
    removeTreeWithPermissions(testDir);
    testDir.clear();
}

bool TempDirTest::canCreateSymlinks() const {
    std::error_code ec;
    const fs::path target = testDir / "symlink_test_target";
    const fs::path link = testDir / "symlink_test_link";

    if (!fs::exists(target, ec)) {
        std::ofstream(target) << "test";
    }

    ec.clear();
    fs::create_symlink(target, link, ec);
    const bool ok = !ec;
    fs::remove(link, ec);
    fs::remove(target, ec);
    return ok;
}
