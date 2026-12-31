// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef ANALYZER_NETWORK_MODEL_H
#define ANALYZER_NETWORK_MODEL_H

#include <string>
#include <cstdint>

namespace process_analyzer {

// Enum for network protocol families
enum class AddressFamily : std::uint8_t {
    iPv4,
    iPv6,
    unknown,
};

// Enum for socket types
enum class SocketType : std::uint8_t {
    tcp,
    udp,
    unknown,
};

struct NetworkConnection {
    std::string protocol;    // e.g., "TCP", "UDP", "TCP6", "UDP6"
    std::string localAddress;  // Local IP address, e.g., "127.0.0.1"
    std::string remoteAddress; // Remote IP address, e.g., "192.168.1.100" or "*"
    uint16_t localPort = 0;        // Local port number
    uint16_t remotePort = 0;       // Remote port number (0 when there is no remote end)
    std::string state;       // e.g., "ESTABLISHED", "LISTEN", "CLOSE_WAIT"; UDP: "ESTABLISHED" or "UNCONN"
    uint64_t inode = 0;               // Socket inode number
    AddressFamily addressFamily = AddressFamily::unknown; // IPv4 or IPv6
    SocketType socketType = SocketType::unknown;     // TCP or UDP only
};

} // namespace process_analyzer

#endif // ANALYZER_NETWORK_MODEL_H
