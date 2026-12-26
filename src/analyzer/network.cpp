// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "analyzer/core.h"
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
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

constexpr int decimalBase = 10;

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

    std::vector<NetworkConnection> parseNetFile(const std::filesystem::path& filePath, std::string_view protocolName, const std::set<uint64_t>& interestingInodes) {
        std::vector<NetworkConnection> connections;
        auto content = utils::readTextFile(filePath);
        if (!content) return connections;

        std::stringstream ss(*content);
        std::string line;
        if (!std::getline(ss, line)) return connections;

        const bool isUdp = protocolName.starts_with("UDP");
        const bool isIpv6 = protocolName.ends_with('6');

        while (std::getline(ss, line)) {
            // sl, local, remote, state, queues, timer, retransmits, uid, timeout, inode
            constexpr size_t inodeField = 9;
            const auto fields = Internal::splitFields(line);
            if (fields.size() <= inodeField) continue;

            const auto inode = utils::parseInteger<uint64_t>(fields[inodeField]);
            if (!inode || !interestingInodes.contains(*inode)) continue;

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
            connections.push_back(std::move(conn));
        }
        return connections;
    }
}

utils::Result<std::vector<NetworkConnection>> ProcessAnalyzer::getNetworkConnections(int pid) const {
    auto fdsResult = getProcessOpenFileDetails(pid);
    if (!fdsResult) {
        return std::unexpected(fdsResult.error());
    }

    std::set<uint64_t> socketInodes;
    constexpr int socketInodePrefixLen = 8; // "socket:["
    constexpr int socketInodeSuffixLen = 1; // "]"

    for (const auto& fdInfo : *fdsResult) {
        if (fdInfo.type == OpenFileType::socket) {
            if (fdInfo.path.starts_with("socket:[") && fdInfo.path.back() == ']' &&
                fdInfo.path.length() > (socketInodePrefixLen + socketInodeSuffixLen))
            {
                std::string_view inodeView(fdInfo.path.data() + socketInodePrefixLen, fdInfo.path.length() - socketInodePrefixLen - socketInodeSuffixLen);
                if (auto parsedInode = utils::parseInteger<uint64_t>(inodeView, decimalBase)) {
                    socketInodes.insert(*parsedInode);
                }
            }
        }
    }

    if (socketInodes.empty()) {
        return std::vector<NetworkConnection>{};
    }

    std::vector<NetworkConnection> connections;
    std::filesystem::path netPath = procPath / "net";

    auto processConnection = [&](const std::filesystem::path& path, std::string_view protoName) {
        auto parsedConnections = parseNetFile(path, protoName, socketInodes);
        for(const auto& conn : parsedConnections) {
            connections.push_back(conn);
        }
    };

    processConnection(netPath / "tcp", "TCP");
    processConnection(netPath / "tcp6", "TCP6");
    processConnection(netPath / "udp", "UDP");
    processConnection(netPath / "udp6", "UDP6");

    return connections;
}

utils::Result<std::vector<NetworkInterfaceStats>> ProcessAnalyzer::getNetworkInterfaceStats() const {
    std::vector<NetworkInterfaceStats> stats;
    std::filesystem::path netDevPath = procPath / "net" / "dev";
    auto contentOpt = utils::readTextFile(netDevPath);
    if (!contentOpt) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::fileNotFound));
    }

    std::stringstream ss(*contentOpt);
    std::string line;
    std::getline(ss, line); // header 1
    std::getline(ss, line); // header 2

    while(std::getline(ss, line)) {
        if (utils::trim(line).empty()) {
            continue;
        }
        std::stringstream lineSs(line);
        std::string interfaceName;
        std::getline(lineSs, interfaceName, ':');
        if (interfaceName.empty()) {
            continue;
        }
        interfaceName = utils::trim(interfaceName);
        
        NetworkInterfaceStats stat;
        stat.interfaceName = interfaceName;
        
        uint64_t dummy1;
        uint64_t dummy2;
        uint64_t dummy3;
        uint64_t dummy4; // For skipping fifo, frame, compressed, multicast
        if (!(lineSs >> stat.rxBytes >> stat.rxPackets >> stat.rxErrors >> stat.rxDropped
                     >> dummy1 >> dummy2 >> dummy3 >> dummy4
                     >> stat.txBytes >> stat.txPackets >> stat.txErrors >> stat.txDropped)) {
            continue;
        }
               
        stats.push_back(stat);
    }
    if (stats.empty()) {
        return std::unexpected(utils::make_error_code(utils::UtilsError::analyzerParsingError));
    }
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
