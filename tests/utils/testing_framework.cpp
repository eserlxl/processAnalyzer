// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "testing_framework.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <cstddef>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/prctl.h>
#include <sys/wait.h>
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

std::string escapeStatusName(const std::string& name) {
    std::string escaped;
    escaped.reserve(name.size());
    for (char ch : name) {
        if (ch == '\\') {
            escaped += "\\\\";
        } else if (ch == '\n') {
            escaped += "\\n";
        } else {
            escaped.push_back(ch);
        }
    }
    return escaped;
}

std::string escapeMapPath(const std::string& path) {
    std::string escaped;
    escaped.reserve(path.size());
    for (char ch : path) {
        if (ch == '\n') {
            escaped += "\\012";
        } else {
            escaped.push_back(ch);
        }
    }
    return escaped;
}

void appendSystemStatMetadata(std::ostringstream& ss, const MockProc::SystemStatData& data) {
    ss << "ctxt " << data.ctxt << '\n'
       << "btime " << data.btime << '\n'
       << "processes " << data.processes << '\n';
}

} // namespace

constexpr int addressPartWidth = 16;

// Column widths matching Linux net/core/net-procfs.c dev_seq_printf_stats.
constexpr int netDevInterfaceWidth = 6;
constexpr int netDevRxBytesWidth = 7;
constexpr int netDevRxPacketsWidth = 7;
constexpr int netDevRxErrsWidth = 4;
constexpr int netDevRxDropWidth = 4;
constexpr int netDevRxFifoWidth = 4;
constexpr int netDevRxFrameWidth = 5;
constexpr int netDevRxCompressedWidth = 10;
constexpr int netDevRxMulticastWidth = 9;
constexpr int netDevTxBytesWidth = 8;
constexpr int netDevTxPacketsWidth = 7;
constexpr int netDevTxErrsWidth = 4;
constexpr int netDevTxDropWidth = 4;
constexpr int netDevTxFifoWidth = 4;
constexpr int netDevTxCollsWidth = 5;
constexpr int netDevTxCarrierWidth = 7;
constexpr int netDevTxCompressedWidth = 10;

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
    for (const auto& arg : args) {
        content += arg;
        content.push_back('\0');
    }
    createProcFile(pid, "cmdline", content);
}

void MockProc::createStatus(int pid, const std::map<std::string, std::string>& data) {
    std::string content;
    for (const auto& pair : data) {
        const std::string value = (pair.first == "Name") ? escapeStatusName(pair.second) : pair.second;
        content += pair.first + ":\t" + value + '\n';
    }
    createProcFile(pid, "status", content);
}

void MockProc::createEnviron(int pid, const std::map<std::string, std::string>& envVars) {
    std::string content;
    for (const auto& pair : envVars) {
        content += pair.first + "=" + pair.second;
        content.push_back('\0');
    }
    createProcFile(pid, "environ", content);
}

void MockProc::createFdDir(int pid, const std::vector<std::pair<int, std::string>>& fds) {
    const fs::path pidPath = std::to_string(pid);
    const fs::path fdRelPath = pidPath / "fd";
    createDirectoryAt(fdRelPath);
    for (const auto& fdPair : fds) {
        createSymlinkAt(fdRelPath / std::to_string(fdPair.first), fdPair.second);
    }
    // IPv4 tables exist even when the process has no sockets of that protocol.
    if (std::ranges::any_of(fds, [](const auto& fdPair) { return fdPair.second.starts_with("socket:["); })) {
        const fs::path netPath = root / pidPath / "net";
        for (const auto* protocol : {"tcp", "udp"}) {
            if (!fs::exists(netPath / protocol)) {
                createSocketTable(pid, protocol, "");
            }
        }
    }
}

void MockProc::createSocketTable(int pid, const std::string& protocol, const std::string& content) {
    createProcFile(pid, "net/" + protocol, content);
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
        ss << " " << escapeMapPath(pathname.string());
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
    std::ostringstream ss;
    ss << pid << " (" << comm << ") "
       << state << " "
       << ppid << " " << pgrp << " " << session << " " << tty_nr << " " << tpgid << " "
       << flags << " "
       << minflt << " " << cminflt << " " << majflt << " " << cmajflt << " "
       << utime << " " << stime << " "
       << cutime << " " << cstime << " "
       << priority << " " << nice << " "
       << num_threads << " "
       << itrealvalue << " "
       << starttime << " " << vsize << " " << rss << " " << rsslim << " "
       << startcode << " " << endcode << " " << startstack << " "
       << kstkesp << " " << kstkeip << " "
       << signal << " " << blocked << " " << sigignore << " " << sigcatch << " "
       << wchan << " "
       << nswap << " " << cnswap << " "
       << exit_signal << " " << processor << " "
       << rt_priority << " " << policy << " "
       << delayacct_blkio_ticks << " "
       << guest_time << " " << cguest_time << " "
       << start_data << " " << end_data << " " << start_brk << " "
       << arg_start << " " << arg_end << " " << env_start << " " << env_end << " "
       << exit_code << '\n';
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
    std::ostringstream ss;
    ss << std::right << std::setw(netDevInterfaceWidth) << interface << ':'
       << ' ' << std::setw(netDevRxBytesWidth) << rx_bytes
       << ' ' << std::setw(netDevRxPacketsWidth) << rx_packets
       << ' ' << std::setw(netDevRxErrsWidth) << rx_errs
       << ' ' << std::setw(netDevRxDropWidth) << rx_drop
       << ' ' << std::setw(netDevRxFifoWidth) << fifo_rx
       << ' ' << std::setw(netDevRxFrameWidth) << frame_rx
       << ' ' << std::setw(netDevRxCompressedWidth) << compressed_rx
       << ' ' << std::setw(netDevRxMulticastWidth) << multicast_rx
       << ' ' << std::setw(netDevTxBytesWidth) << tx_bytes
       << ' ' << std::setw(netDevTxPacketsWidth) << tx_packets
       << ' ' << std::setw(netDevTxErrsWidth) << tx_errs
       << ' ' << std::setw(netDevTxDropWidth) << tx_drop
       << ' ' << std::setw(netDevTxFifoWidth) << fifo_tx
       << ' ' << std::setw(netDevTxCollsWidth) << colls_tx
       << ' ' << std::setw(netDevTxCarrierWidth) << carrier_tx
       << ' ' << std::setw(netDevTxCompressedWidth) << compressed_tx;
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
    std::ostringstream ss;
    ss << "cpu  " << data.toString() << '\n';
    appendSystemStatMetadata(ss, data);
    createFileAt("stat", ss.str());
}

void MockProc::createSystemStat(const std::vector<SystemStatData>& perCpuData) {
    if (perCpuData.empty()) {
        createSystemStat(SystemStatData{});
        return;
    }
    std::ostringstream ss;
    ss << "cpu  " << perCpuData[0].toString() << '\n';
    for (size_t i = 1; i < perCpuData.size(); ++i) {
        ss << "cpu" << (i - 1) << ' ' << perCpuData[i].toString() << '\n';
    }
    appendSystemStatMetadata(ss, perCpuData[0]);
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

    ProcStatData stat = options.statData;
    if (options.populateDefaultStat) {
        if (stat.pid == 0) stat.pid = threadId;
        if (stat.comm.empty() && !options.name.empty()) stat.comm = options.name;
        if (stat.ppid == 0) stat.ppid = parentPid;
        if (stat.state == '\0') stat.state = 'R';
    }

    createFileAt(taskRelPath / "stat", stat.toString());

    auto createLinkToParent = [&](const std::string& name) {
        const fs::path target = fs::path("..") / ".." / name;
        createSymlinkAt(taskRelPath / name, target);
    };

    createLinkToParent("exe");
    createLinkToParent("cwd");
    createLinkToParent("root");
    createLinkToParent("maps");
    createLinkToParent("environ");

    if (!options.name.empty()) {
        createFileAt(taskRelPath / "comm", options.name + "\n");
    }
}

void MockProc::addProcess(int pid, const AddProcessOptions& options) {
    createDirectoryAt(std::to_string(pid));

    const bool shouldCreateStat = (options.statData.pid != 0) || options.populateDefaultStat;
    ProcStatData statToCreate = options.statData;
    if (shouldCreateStat) {
        if (options.populateDefaultStat) {
            if (statToCreate.pid == 0) statToCreate.pid = pid;
            if (statToCreate.comm.empty() && !options.name.empty()) statToCreate.comm = options.name;
            if (statToCreate.ppid == 0 && pid != 1) statToCreate.ppid = 1;
            if (statToCreate.state == '\0') statToCreate.state = 'R';
        }
        if (options.ppid != -1) {
            statToCreate.ppid = options.ppid;
        }
    }

    std::map<std::string, std::string> statusData;
    statusData["Name"] = options.name;
    statusData["Pid"] = std::to_string(pid);
    if (shouldCreateStat) {
        statusData["PPid"] = std::to_string(statToCreate.ppid);
        statusData["State"] = std::string(1, statToCreate.state);
        statusData["Tgid"] = std::to_string(pid);
    } else if (options.ppid != -1) {
        statusData["PPid"] = std::to_string(options.ppid);
    }
    for (const auto& pair : options.statusExtra) {
        statusData[pair.first] = pair.second;
    }
    createStatus(pid, statusData);

    if (options.cmdlineArgs) {
        createCmdline(pid, *options.cmdlineArgs);
    } else if (!options.name.empty()) {
        createCmdline(pid, {options.name});
    } else {
        createCmdline(pid, {});
    }

    if (!options.exePath.empty()) createSymlinkAt(std::to_string(pid) + "/exe", options.exePath);
    if (!options.cwdPath.empty()) createSymlinkAt(std::to_string(pid) + "/cwd", options.cwdPath);
    if (!options.rootPath.empty()) createSymlinkAt(std::to_string(pid) + "/root", options.rootPath);

    if (options.environVars) createEnviron(pid, *options.environVars);
    if (!options.fds.empty()) createFdDir(pid, options.fds);
    
    if (!options.name.empty()) createComm(pid, options.name);

    if (options.ioStats) createIo(pid, *options.ioStats);

    if (shouldCreateStat) {
        createStat(pid, statToCreate);
    }

    if (options.maps) createMaps(pid, *options.maps);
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
    if (!options_.maps) options_.maps.emplace();
    options_.maps->push_back(mapEntry);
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

ScopedPermissionsGuard::ScopedPermissionsGuard(fs::path path, fs::perms temporaryPerms)
    : targetPath(std::move(path)) {
    std::error_code ec;
    const auto currentPerms = fs::status(targetPath, ec).permissions();
    if (ec) return;
    fs::permissions(targetPath, temporaryPerms, fs::perm_options::replace, ec);
    if (!ec) originalPerms = currentPerms;
}

ScopedPermissionsGuard::~ScopedPermissionsGuard() {
    if (originalPerms == fs::perms::unknown) return;
    std::error_code ec;
    fs::permissions(targetPath, originalPerms, fs::perm_options::replace, ec);
}

bool refuseSystemCalls(const std::vector<unsigned>& calls, unsigned error) {
    std::vector filter{sock_filter{.code = BPF_LD | BPF_W | BPF_ABS, .jt = 0, .jf = 0, .k = offsetof(seccomp_data, nr)}};
    for (const auto call : calls) {
        filter.push_back({.code = BPF_JMP | BPF_JEQ | BPF_K, .jt = 0, .jf = 1, .k = call});
        filter.push_back({.code = BPF_RET | BPF_K, .jt = 0, .jf = 0, .k = SECCOMP_RET_ERRNO | error});
    }
    filter.push_back({.code = BPF_RET | BPF_K, .jt = 0, .jf = 0, .k = SECCOMP_RET_ALLOW});
    const sock_fprog program{.len = static_cast<unsigned short>(filter.size()), .filter = filter.data()};
    return ::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0 && ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
}

bool canRefuseSystemCalls() {
    // Where a filter may be installed, only the missing program is wrong.
    return ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, nullptr) == -1 && errno == EFAULT;
}

ChildProcess::ChildProcess() {
    const pid_t parentPid = ::getpid();
    childPid = ::fork();
    if (childPid < 0) {
        throw std::system_error(errno, std::generic_category(), "ChildProcess: fork");
    }
    if (childPid == 0) {
        // The parent may have exited before the kernel could notify us.
        if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parentPid) {
            ::_exit(EXIT_FAILURE);
        }
        ::pause();
        ::_exit(0);
    }
}

ChildProcess::~ChildProcess() {
    // A test may have waited for the child already. Its number can belong to another process then.
    if (::waitpid(childPid, nullptr, WNOHANG) == 0) {
        ::kill(childPid, SIGKILL);
        ::waitpid(childPid, nullptr, 0);
    }
}
