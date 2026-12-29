// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/network_model.h"
#include "utils/file.h"
#include "utils/string.h"

#include <algorithm>
#include <arpa/inet.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <optional>
#include <ranges>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace process_analyzer {

namespace {
    constexpr int hexBase = 16;

    struct IpPortInfo {
        std::string ip;
        uint16_t port;
    };

    // Reads "0100007F:1F90". The kernel prints the 32-bit words of an address as numbers in the byte order
    // of this machine, so the parsed words hold the bytes of the address again.
    std::optional<IpPortInfo> parseIpPort(std::string_view endpoint, bool isIpv6) {
        constexpr size_t wordDigits = 8;
        constexpr size_t portDigits = 4;
        const size_t addressDigits = isIpv6 ? 4 * wordDigits : wordDigits;
        if (endpoint.size() != addressDigits + 1 + portDigits || endpoint[addressDigits] != ':') return std::nullopt;

        const auto port = utils::parseInteger<uint16_t>(endpoint.substr(addressDigits + 1), hexBase);
        if (!port) return std::nullopt;

        std::vector<uint32_t> words;
        for (size_t start = 0; start < addressDigits; start += wordDigits) {
            const auto word = utils::parseInteger<uint32_t>(endpoint.substr(start, wordDigits), hexBase);
            if (!word) return std::nullopt;
            words.push_back(*word);
        }

        std::array<char, INET6_ADDRSTRLEN> text{};
        if (::inet_ntop(isIpv6 ? AF_INET6 : AF_INET, words.data(), text.data(), text.size()) == nullptr) return std::nullopt;
        return IpPortInfo{.ip = text.data(), .port = *port};
    }

    std::string_view getSocketState(uint8_t state, bool isUdp) {
        if (state == TCP_ESTABLISHED) return "ESTABLISHED";
        if (isUdp) return state == TCP_CLOSE ? "UNCONN" : "UNKNOWN";
        switch (state) {
            case TCP_SYN_SENT: return "SYN_SENT";
            case TCP_SYN_RECV: return "SYN_RECV";
            case TCP_FIN_WAIT1: return "FIN_WAIT1";
            case TCP_FIN_WAIT2: return "FIN_WAIT2";
            case TCP_TIME_WAIT: return "TIME_WAIT";
            case TCP_CLOSE: return "CLOSE";
            case TCP_CLOSE_WAIT: return "CLOSE_WAIT";
            case TCP_LAST_ACK: return "LAST_ACK";
            case TCP_LISTEN: return "LISTEN";
            case TCP_CLOSING: return "CLOSING";
            default: return "UNKNOWN";
        }
    }

    void parseNetFile(std::string content, std::string_view protocolName, Internal::SocketTableCache::Table& table,
                      const std::unordered_set<uint64_t>* inodes) {
        std::istringstream ss(std::move(content));
        std::string line;
        if (!std::getline(ss, line)) return;

        const bool isUdp = protocolName.starts_with("UDP");
        const bool isIpv6 = protocolName.ends_with('6');

        while (std::getline(ss, line)) {
            // sl, local, remote, state, queues, timer, retransmits, uid, timeout, inode
            constexpr size_t inodeField = 9;
            const auto fields = Internal::splitFields(line);
            if (fields.size() <= inodeField) continue;

            const auto inode = utils::parseInteger<uint64_t>(fields[inodeField]);
            if (!inode || (inodes && !inodes->contains(*inode))) continue;

            auto local = parseIpPort(fields[1], isIpv6);
            auto remote = parseIpPort(fields[2], isIpv6);
            const auto state = utils::parseInteger<uint8_t>(fields[3], hexBase);
            if (!local || !remote || !state) continue;

            const bool noPeer = fields[2].find_first_not_of("0:") == std::string_view::npos;
            NetworkConnection conn;
            conn.protocol = protocolName;
            conn.localAddress = std::move(local->ip);
            conn.remoteAddress = noPeer ? "*" : std::move(remote->ip);
            conn.localPort = local->port;
            conn.remotePort = remote->port;
            conn.state = getSocketState(*state, isUdp);
            conn.inode = *inode;
            conn.addressFamily = isIpv6 ? AddressFamily::iPv6 : AddressFamily::iPv4;
            conn.socketType = isUdp ? SocketType::udp : SocketType::tcp;
            table.try_emplace(*inode, table.size(), std::move(conn));
        }
    }

    utils::Result<std::unordered_set<uint64_t>> socketInodes(const Internal::ProcessDirectory& directory,
                                                            std::filesystem::directory_iterator it) {
        constexpr std::string_view prefix = "socket:[";
        std::unordered_set<uint64_t> inodes;
        std::error_code ec;
        for (; !ec && it != std::filesystem::directory_iterator{}; it.increment(ec)) {
            const auto name = it->path().filename().string();
            if (!utils::parseInteger<int>(name)) continue;
            const auto target = directory.readLink(("fd/" + name).c_str());
            if (!target) {
                // A descriptor may have closed since the directory was listed. A socket link is always short.
                if (target.error() == std::errc::no_such_file_or_directory ||
                    target.error() == std::errc::filename_too_long) continue;
                ec = target.error();
                break;
            }
            std::string_view link = *target;
            if (!link.starts_with(prefix) || !link.ends_with(']')) continue;
            link.remove_prefix(prefix.size());
            link.remove_suffix(1);
            if (auto inode = utils::parseInteger<uint64_t>(link)) inodes.insert(*inode);
        }
        if (ec) return std::unexpected(Internal::directoryError(ec, utils::UtilsError::analyzerProcessNotFound));
        return inodes;
    }

    // Appends the wanted sockets of one network namespace in the order of its tables. With `shared`, the tables keep
    // all sockets for other processes. If a process exits mid-read, another one can supply the remaining tables.
    std::error_code appendSockets(Internal::SocketTableCache::NamespaceTable& tables, bool shared, const auto& readFile,
                                  const std::unordered_set<uint64_t>& wanted, std::vector<NetworkConnection>& result) {
        constexpr auto files = std::to_array<std::pair<const char*, std::string_view>>({
            {"net/tcp", "TCP"}, {"net/tcp6", "TCP6"}, {"net/udp", "UDP"}, {"net/udp6", "UDP6"},
        });
        auto& [nextFile, table, readAt] = tables;
        for (; nextFile < files.size(); ++nextFile) {
            const auto& [path, protocol] = files[nextFile];
            auto content = readFile(path);
            if (content) {
                parseNetFile(std::move(*content), protocol, table, shared ? nullptr : &wanted);
            } else if (content.error() != std::errc::no_such_file_or_directory || !protocol.ends_with('6')) {
                return content.error(); // Only a system without IPv6 has fewer tables.
            }
            readAt = std::chrono::steady_clock::now();
        }

        using Row = Internal::SocketTableCache::Row;
        std::vector<const Row*> matches;
        for (const auto inode : wanted) {
            if (const auto row = table.find(inode); row != table.end()) matches.push_back(&row->second);
        }
        std::ranges::sort(matches, {}, &Row::order);
        for (const auto* row : matches) result.push_back(row->connection);
        return {};
    }
}

utils::Result<std::vector<NetworkConnection>> Internal::SocketTableCache::connections(pid_t pid) {
    std::error_code ec;
    std::filesystem::directory_iterator fds(procPath / std::to_string(pid) / "fd", ec);
    if (ec) return std::unexpected(processDirectoryError(procPath, ec));

    const auto directory = ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());
    const auto inodes = socketInodes(*directory, std::move(fds));
    if (!inodes) return std::unexpected(inodes.error());
    std::vector<NetworkConnection> result;
    if (inodes->empty()) return result;

    const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
    const auto net = directory->readLink("ns/net");
    if (!net && net.error() == std::errc::no_such_process) return std::unexpected(notFound);
    const auto readOwn = [&](const char* path) {
        auto content = directory->readFile(path);
        // The tables of a process that ended are missing too, and that must not pass for a system without IPv6.
        if (!content && (content.error() == std::errc::no_such_process ||
                         (content.error() == std::errc::no_such_file_or_directory && net && !directory->readLink("ns/net")))) {
            content = std::unexpected(notFound);
        }
        return content;
    };
    const auto sharedTables = [&](const std::string& ns) -> NamespaceTable& {
        auto& found = (*tables)[ns];
        if (std::chrono::steady_clock::now() - found.readAt > maxTableAge) found = {};
        return found;
    };
    NamespaceTable unshared;
    const bool shared = tables && net;
    if (const auto error = appendSockets(shared ? sharedTables(*net) : unshared, shared, readOwn, *inodes, result)) {
        return std::unexpected(error);
    }
    if (!net || result.size() == inodes->size()) return result;

    // systemd and container engines open a socket and pass it on to a program in a network namespace of its own.
    // Such a socket stays in the tables of the namespace that it was opened in, which is usually ours.
    const auto self = procPath / "self";
    const auto ours = std::filesystem::read_symlink(self / "ns/net", ec).string();
    if (ec || ours == *net) return result;
    const auto readOurs = [&](const char* path) { return utils::readTextFile(self / path); };
    NamespaceTable unsharedOurs;
    if (const auto error = appendSockets(tables ? sharedTables(ours) : unsharedOurs, tables.has_value(), readOurs, *inodes, result)) {
        return std::unexpected(error);
    }
    return result;
}

utils::Result<std::vector<NetworkConnection>> ProcessAnalyzer::getNetworkConnections(int pid) const {
    return Internal::SocketTableCache{.procPath = procPath, .tables = std::nullopt}.connections(pid);
}

utils::Result<std::vector<NetworkInterfaceStats>> ProcessAnalyzer::getNetworkInterfaceStats() const {
    std::vector<NetworkInterfaceStats> stats;
    std::filesystem::path netDevPath = procPath / "net" / "dev";
    auto contentOpt = utils::readTextFile(netDevPath);
    if (!contentOpt) {
        return std::unexpected(contentOpt.error());
    }

    const auto parsingError = std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    for (const auto line : *contentOpt | std::views::split('\n') | std::views::drop(2)) {
        const std::string_view row(line);
        if (row.find_first_not_of(" \t") == std::string_view::npos) continue;
        const auto colon = row.find(':');
        if (colon == std::string_view::npos) return parsingError;

        auto& stat = stats.emplace_back();
        stat.interfaceName = utils::trim(row.substr(0, colon));
        const auto counters = std::to_array<uint64_t*>({
            &stat.rxBytes, &stat.rxPackets, &stat.rxErrors, &stat.rxDropped,
            nullptr, nullptr, nullptr, nullptr, // fifo, frame, compressed, multicast
            &stat.txBytes, &stat.txPackets, &stat.txErrors, &stat.txDropped,
        });
        const auto fields = Internal::splitFields(row.substr(colon + 1));
        if (stat.interfaceName.empty() || !Internal::parseCounters(fields, counters)) return parsingError;
    }
    if (stats.empty()) return parsingError;
    return stats;
}

utils::Result<std::vector<NetworkInterfaceRates>> ProcessAnalyzer::getNetworkInterfaceRates(
    std::chrono::milliseconds duration) const {
    auto snap1 = getNetworkInterfaceStats();
    if (!snap1) return std::unexpected(snap1.error());
    const auto t1 = std::chrono::steady_clock::now();

    std::this_thread::sleep_for(duration);

    auto snap2 = getNetworkInterfaceStats();
    if (!snap2) return std::unexpected(snap2.error());
    const auto t2 = std::chrono::steady_clock::now();

    const auto elapsed = t2 - t1;

    std::unordered_map<std::string, const NetworkInterfaceStats*> map1;
    map1.reserve(snap1->size());
    for (const auto& s : *snap1) {
        map1.emplace(s.interfaceName, &s);
    }

    std::vector<NetworkInterfaceRates> rates;
    rates.reserve(snap2->size());
    for (const auto& s2 : *snap2) {
        auto it = map1.find(s2.interfaceName);
        if (it == map1.end()) continue;
        const auto& s1 = *it->second;
        NetworkInterfaceRates r;
        r.interfaceName   = s2.interfaceName;
        r.rxBytesPerSec   = Internal::counterRate(s1.rxBytes, s2.rxBytes, elapsed);
        r.txBytesPerSec   = Internal::counterRate(s1.txBytes, s2.txBytes, elapsed);
        r.rxPacketsPerSec = Internal::counterRate(s1.rxPackets, s2.rxPackets, elapsed);
        r.txPacketsPerSec = Internal::counterRate(s1.txPackets, s2.txPackets, elapsed);
        rates.push_back(std::move(r));
    }
    return rates;
}

} // namespace process_analyzer
