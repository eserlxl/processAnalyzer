// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
#include "analyzer/internal/filter_helpers.h"
#include "analyzer/internal/helpers.h"
#include "analyzer/network_model.h"
#include "utils/file.h"
#include "utils/string.h"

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

    using Criteria = ProcessFilter::NetworkFilterCriteria;
    using NamespaceTable = Internal::SocketTableCache::NamespaceTable;

    // Whether a table can hold a socket that passes the filter.
    bool canMatch(const Criteria& filter, std::string_view protocol) {
        const bool isUdp = protocol.starts_with("UDP");
        if (filter.socketType && *filter.socketType != (isUdp ? SocketType::udp : SocketType::tcp)) return false;
        const auto family = protocol.ends_with('6') ? AddressFamily::iPv6 : AddressFamily::iPv4;
        if (filter.addressFamily && *filter.addressFamily != family) return false;
        if (!filter.state || filter.state == "ESTABLISHED" || filter.state == "UNKNOWN") return true;
        return isUdp == (filter.state == "UNCONN");
    }

    // Passes the connections of a table to `use`: those with a wanted inode, or all that a program holds.
    void parseNetFile(std::string content, std::string_view protocolName,
                      const std::unordered_set<uint64_t>* wanted, const auto& use) {
        auto ss = Internal::textStream(std::move(content));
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
            // No program holds a socket without an inode, such as one in TIME_WAIT.
            if (!inode || *inode == 0 || (wanted && !wanted->contains(*inode))) continue;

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
            use(std::move(conn));
        }
    }

    // Whether `match` accepts the inode of an open socket of the process.
    utils::Result<bool> anySocket(const std::filesystem::path& procPath,
                                  const Internal::ProcessDirectory& directory, const auto& match) {
        return directory.anyOpenFile(procPath, [&](std::string_view link) {
            constexpr std::string_view prefix = "socket:[";
            if (!link.starts_with(prefix) || !link.ends_with(']')) return false;
            link.remove_prefix(prefix.size());
            link.remove_suffix(1);
            const auto inode = utils::parseInteger<uint64_t>(link);
            return inode && match(*inode);
        });
    }

    // Reads the tables of one network namespace. If a process exits mid-read, another one can supply the remaining tables.
    std::error_code readTables(NamespaceTable& tables, const auto& readFile, const Criteria* filter,
                               const std::unordered_set<uint64_t>* wanted, const auto& use) {
        constexpr auto files = std::to_array<std::pair<const char*, std::string_view>>({
            {"net/tcp", "TCP"}, {"net/tcp6", "TCP6"}, {"net/udp", "UDP"}, {"net/udp6", "UDP6"},
        });
        for (; tables.nextFile < files.size(); ++tables.nextFile) {
            const auto& [path, protocol] = files[tables.nextFile];
            if (filter && !canMatch(*filter, protocol)) continue;
            auto content = readFile(path);
            if (content) {
                parseNetFile(std::move(*content), protocol, wanted, use);
            } else if (content.error() != std::errc::no_such_file_or_directory || !protocol.ends_with('6')) {
                return content.error(); // Only a system without IPv6 has fewer tables.
            }
            tables.readAt = std::chrono::steady_clock::now();
        }
        return {};
    }

    // Searches the process's own network namespace and then ours, until `search` returns true or an error.
    // systemd and container engines open a socket and pass it on to a program in a network namespace of its own.
    // Such a socket stays in the tables of the namespace that it was opened in, which is usually ours.
    utils::Result<bool> searchNamespaces(const std::filesystem::path& procPath, const Internal::ProcessDirectory& directory,
                                         const utils::Result<std::string>& net, const auto& search) {
        const auto notFound = utils::make_error_code(utils::UtilsError::analyzerProcessNotFound);
        if (!net && net.error() == std::errc::no_such_process) return std::unexpected(notFound);
        const auto readOwn = [&](const char* path) {
            auto content = directory.readFile(path);
            // A process that has ended or moved to another namespace cannot tell what the tables of this one hold.
            if (net ? directory.readLink("ns/net") != net : !content && content.error() == std::errc::no_such_process) {
                content = std::unexpected(notFound);
            }
            return content;
        };
        const utils::Result<bool> found = search(net.value_or(""), readOwn);
        if (!found || *found || !net) return found;

        std::error_code ec;
        const auto self = procPath / "self";
        const auto ours = std::filesystem::read_symlink(self / "ns/net", ec).string();
        if (ec || ours == *net) return false;
        return search(ours, [&](const char* path) { return utils::readTextFile(self / path); });
    }

    // Reads the connections of one process. With a filter, it skips the tables that cannot hold a match.
    utils::Result<std::vector<NetworkConnection>> processConnections(
        const std::filesystem::path& procPath, const Internal::ProcessDirectory& directory, const Criteria* filter = nullptr) {
        std::unordered_set<uint64_t> wanted;
        const auto listed = anySocket(procPath, directory, [&](uint64_t inode) {
            wanted.insert(inode);
            return false;
        });
        if (!listed) return std::unexpected(listed.error());

        std::vector<NetworkConnection> result;
        if (wanted.empty()) return result;
        const auto search = [&](const std::string&, const auto& readFile) -> utils::Result<bool> {
            NamespaceTable tables;
            const auto error = readTables(tables, readFile, filter, &wanted, [&](NetworkConnection connection) {
                wanted.erase(connection.inode);
                result.push_back(std::move(connection));
            });
            if (error) return std::unexpected(error);
            return wanted.empty();
        };
        const auto found = searchNamespaces(procPath, directory, directory.readLink("ns/net"), search);
        if (!found) return std::unexpected(found.error());
        return result;
    }
}

utils::Result<bool> Internal::SocketTableCache::matches(pid_t pid, const ProcessFilter::NetworkFilterCriteria& filter) {
    const auto directory = ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());
    const auto net = directory->readLink("ns/net");
    if (!net) { // Nobody else can use the tables of this process, so only the rows of its own sockets count.
        return processConnections(procPath, *directory, &filter).transform(
            [&](const auto& connections) { return passesNetworkFilter(filter, connections); });
    }
    const auto search = [&](const std::string& ns, const auto& readFile) -> utils::Result<bool> {
        auto& found = tables[ns];
        if (std::chrono::steady_clock::now() - found.readAt > maxTableAge) found = {};
        if (found.nextFile == 0) {
            // Tables take milliseconds to read, so only a process with a socket is worth the first one.
            const auto hasSocket = anySocket(procPath, *directory, [](uint64_t) { return true; });
            if (!hasSocket || !*hasSocket) return hasSocket;
        }
        const auto error = readTables(found, readFile, &filter, nullptr, [&](const NetworkConnection& connection) {
            if (passesNetworkFilter(filter, {&connection, 1})) found.inodes.insert(connection.inode);
        });
        if (error) return std::unexpected(error);
        if (found.inodes.empty()) return false;
        return anySocket(procPath, *directory, [&](uint64_t inode) { return found.inodes.contains(inode); });
    };
    return searchNamespaces(procPath, *directory, net, search);
}

utils::Result<bool> Internal::hasOpenSocket(const std::filesystem::path& procPath,
                                            const ProcessFilter::NetworkFilterCriteria& filter) {
    NamespaceTable tables;
    bool found = false;
    const auto readFile = [&](const char* path) { return utils::readTextFile(procPath / "self" / path); };
    const auto error = readTables(tables, readFile, &filter, nullptr, [&](const NetworkConnection& connection) {
        found = found || passesNetworkFilter(filter, {&connection, 1});
    });
    if (error && !found) return std::unexpected(error);
    return found;
}

utils::Result<std::vector<NetworkConnection>> ProcessAnalyzer::getNetworkConnections(int pid) const {
    const auto directory = Internal::ProcessDirectory::open(procPath, pid);
    if (!directory) return std::unexpected(directory.error());
    return processConnections(procPath, *directory);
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
