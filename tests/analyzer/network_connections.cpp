// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/network_model.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h" // For MockProc

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <chrono>
#include <climits>
#include <fcntl.h>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <netinet/in.h>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {

constexpr bool littleEndian = std::endian::native == std::endian::little;

std::string loopbackTcpTable() {
    const std::string loopback = littleEndian ? "0100007F" : "7F000001";
    return "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
           "   0: " + loopback + ":1F90 " + loopback + ":0050 01 00000000:00000000 00:00000000 00000000 "
           " 1000        0 12345 1 0000000000000000 100 0 0 10 0\n";
}

} // namespace

// Test suite for ProcessAnalyzer::getNetworkConnections. The analyzer collects
// the socket inodes referenced by a process's open fds, then matches them
// against the inode column of /proc/<pid>/net/{tcp,tcp6,udp,udp6}.
class GetNetworkConnectionsTest : public ::testing::Test {
protected:
    static constexpr int kSocketFd = 10;
    static constexpr int kMatchingPid = 100;
    static constexpr int kNonMatchingPid = 200;
    static constexpr uint16_t kExpectedLocalPort = 8080;  // 0x1F90
    static constexpr uint16_t kExpectedRemotePort = 80;   // 0x0050

    MockProc mockProc{"mock_proc_net_conn_test"};
    ProcessAnalyzer analyzer{mockProc.getPath()};

    void SetUp() override {
        // A process owning a socket fd whose inode (12345) appears in net/tcp.
        mockProc.buildProcess(kMatchingPid).withName("netproc").withParent(1)
            .withFd(kSocketFd, "socket:[12345]").create();
        // A process whose socket inode (99999) is absent from net/tcp.
        mockProc.buildProcess(kNonMatchingPid).withName("lonely").withParent(1)
            .withFd(kSocketFd, "socket:[99999]").create();

        const auto tcpContent = loopbackTcpTable();
        mockProc.createSocketTable(kMatchingPid, "tcp", tcpContent);
        mockProc.createSocketTable(kNonMatchingPid, "tcp", tcpContent);
    }
};

TEST_F(GetNetworkConnectionsTest, ParsesMatchingTcpConnection) {
    auto result = analyzer.getNetworkConnections(kMatchingPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);

    const NetworkConnection& conn = result.value().front();
    EXPECT_EQ(conn.protocol, "TCP");
    EXPECT_EQ(conn.socketType, SocketType::tcp);
    EXPECT_EQ(conn.localAddress, "127.0.0.1");
    EXPECT_EQ(conn.localPort, kExpectedLocalPort);
    EXPECT_EQ(conn.remoteAddress, "127.0.0.1");
    EXPECT_EQ(conn.remotePort, kExpectedRemotePort);
    EXPECT_EQ(conn.state, "ESTABLISHED");
}

TEST_F(GetNetworkConnectionsTest, ReturnsEmptyWhenNoInodeMatches) {
    auto result = analyzer.getNetworkConnections(kNonMatchingPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

using NetworkConnectionTest = TempDirTest;

TEST_F(NetworkConnectionTest, FindsListenerWithAnOpenFileBeyondPathMax) {
    constexpr int directoryFlags = O_RDONLY | O_DIRECTORY | O_CLOEXEC;
    std::optional<utils::ScopedFd> dir(std::in_place, ::open(testDir.c_str(), directoryFlags));
    ASSERT_GE(dir->get(), 0);
    const std::string name(NAME_MAX, 'd');
    for (size_t length = 0; length < PATH_MAX; length += name.size() + 1) {
        ASSERT_EQ(::mkdirat(dir->get(), name.c_str(), 0700), 0);
        dir.emplace(::openat(dir->get(), name.c_str(), directoryFlags));
        ASSERT_GE(dir->get(), 0);
    }
    const utils::ScopedFd file(::openat(dir->get(), "file", O_CREAT | O_RDWR | O_CLOEXEC, 0600));
    ASSERT_GE(file.get(), 0);

    // The folder closes after the socket opens, so the search meets the file first.
    const utils::ScopedFd listener(::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0));
    dir.reset();
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    auto* endpoint = reinterpret_cast<sockaddr*>(&address);
    socklen_t size = sizeof(address);
    if (listener.get() < 0 || ::bind(listener.get(), endpoint, size) != 0) {
        GTEST_SKIP() << "No IPv4 loopback address here: " << std::generic_category().message(errno);
    }
    ASSERT_EQ(::listen(listener.get(), 1), 0);
    ASSERT_EQ(::getsockname(listener.get(), endpoint, &size), 0);
    const auto port = ntohs(address.sin_port);

    const ProcessAnalyzer analyzer;
    const auto connections = analyzer.getNetworkConnections(::getpid());
    ASSERT_TRUE(connections.has_value()) << connections.error().message();
    EXPECT_TRUE(std::ranges::any_of(*connections, [port](const NetworkConnection& conn) {
        return conn.localAddress == "127.0.0.1" && conn.localPort == port && conn.state == "LISTEN";
    }));

    ProcessFilter filter;
    filter.pidFilter = ::getpid();
    filter.networkConnectionFilter.emplace().localPort = port;
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    EXPECT_TRUE(std::ranges::contains(*matches, ::getpid(), &ProcessInfo::pid));
}

// Standalone test for UDP protocol parsing — verifies net/udp is read and that
// the matched connection reports protocol "UDP".
TEST(GetNetworkConnectionsUdp, ParsesMatchingUdpConnection) {
    constexpr int kUdpPid = 300;
    constexpr int kUdpSocketFd = 5;
    constexpr uint16_t kUdpLocalPort = 5353;  // 0x14E9

    MockProc mockProc("mock_proc_net_conn_udp_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kUdpPid).withName("udpproc").withParent(1)
        .withFd(kUdpSocketFd, "socket:[3000000123]").create();

    // A socket inode can exceed INT_MAX.
    const std::string udpContent =
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000:14E9 00000000:0000 07 00000000:00000000 00:00000000 00000000  1000        0 3000000123 2 0000000000000000\n";
    mockProc.createSocketTable(kUdpPid, "udp", udpContent);

    auto result = analyzer.getNetworkConnections(kUdpPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().protocol, "UDP");
    EXPECT_EQ(result.value().front().socketType, SocketType::udp);
    EXPECT_EQ(result.value().front().localPort, kUdpLocalPort);
    EXPECT_EQ(result.value().front().inode, 3'000'000'123ULL);
}

// Standalone test for TCP6 protocol — verifies net/tcp6 is read and that the matched
// connection reports protocol "TCP6" with the expected local port.
TEST(GetNetworkConnectionsTcp6, ParsesTcp6Connection) {
    constexpr int kTcp6Pid = 400;
    constexpr int kTcp6SocketFd = 7;
    constexpr uint16_t kTcp6LocalPort = 9000; // 0x2328

    MockProc mockProc("mock_proc_net_conn_tcp6_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.buildProcess(kTcp6Pid).withName("tcp6proc").withParent(1)
        .withFd(kTcp6SocketFd, "socket:[88888]").create();

    // ::1:9000 in LISTEN state, inode 88888.
    const std::string loopback = littleEndian ? "00000000000000000000000001000000"
                                              : "00000000000000000000000000000001";
    const std::string tcp6Content =
        "  sl  local_address                         remote_address                        st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: " + loopback + ":2328 00000000000000000000000000000000:0000 0A "
        "00000000:00000000 00:00000000 00000000  1000        0 88888 1 0000000000000000 100 0 0 10 0\n";
    mockProc.createSocketTable(kTcp6Pid, "tcp6", tcp6Content);

    auto result = analyzer.getNetworkConnections(kTcp6Pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().protocol, "TCP6");
    EXPECT_EQ(result.value().front().socketType, SocketType::tcp);
    EXPECT_EQ(result.value().front().localPort, kTcp6LocalPort);
}

class SocketTableTest : public ::testing::Test {
protected:
    static constexpr int pid = 100;
    static constexpr int socketFd = 10;
    static constexpr std::string_view header =
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n";

    MockProc mockProc{"mock_proc_socket_table"};
    ProcessAnalyzer analyzer{mockProc.getPath()};

    void SetUp() override {
        mockProc.buildProcess(pid).withName("netproc").withParent(1)
            .withFd(socketFd, "socket:[1000]").create();
    }
};

TEST_F(SocketTableTest, IgnoresInodeMatchInUidField) {
    mockProc.createSocketTable(pid, "tcp", std::string(header) +
        "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 12345\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST_F(SocketTableTest, DropsBrokenRowsAndKeepsValidRow) {
    constexpr std::array brokenRows{
        "   0: 00000000:10000 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1000\n",
        "   0: 00000000:50 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1000\n",
        "   0: 00000000:1F90 0000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1000\n",
        "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000\n",
        "   0: 00000000:1F90 00000000:0000 X1 00000000:00000000 00:00000000 00000000 500 0 1000\n",
        "   0: 00000000:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1000x 1000\n",
    };
    constexpr std::string_view validRow =
        "   1: 00000000:01BB 00000000:0000 FF 00000000:00000000 00:00000000 00000000\t500 0 01000\n";

    for (const auto* brokenRow : brokenRows) {
        SCOPED_TRACE(brokenRow);
        mockProc.createSocketTable(pid, "tcp", (std::string(header) + brokenRow).append(validRow));

        const auto result = analyzer.getNetworkConnections(pid);
        ASSERT_TRUE(result.has_value());
        EXPECT_EQ(result->size(), 1U);
        ASSERT_FALSE(result->empty());
        EXPECT_EQ(result->back().localPort, 443U);
        EXPECT_EQ(result->back().inode, 1000U);
        EXPECT_EQ(result->back().state, "UNKNOWN");
    }
}

TEST_F(SocketTableTest, DecodesNativeIpv6WordsAndMappedIpv4) {
    constexpr const char* localEndpoint = littleEndian ? "B80D012078563412EFCDAB9004030201:01BB"
                                                      : "20010DB81234567890ABCDEF01020304:01BB";
    constexpr const char* remoteEndpoint = littleEndian ? "0000000000000000FFFF0000010200C0:0050"
                                                       : "00000000000000000000FFFFC0000201:0050";
    mockProc.createSocketTable(pid, "tcp6", std::string(header) +
        "   0: " + localEndpoint + " " + remoteEndpoint +
        " 01 00000000:00000000 00:00000000 00000000 500 0 1000\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(result->front().localAddress, "2001:db8:1234:5678:90ab:cdef:102:304");
    EXPECT_EQ(result->front().remoteAddress, "::ffff:192.0.2.1");
    EXPECT_EQ(result->front().addressFamily, AddressFamily::iPv6);
}

TEST_F(SocketTableTest, StateFilterFindsEachTcpState) {
    for (const auto& [code, state] : {
             std::pair{"01", "ESTABLISHED"}, std::pair{"02", "SYN_SENT"}, std::pair{"03", "SYN_RECV"},
             std::pair{"04", "FIN_WAIT1"}, std::pair{"05", "FIN_WAIT2"}, std::pair{"06", "TIME_WAIT"},
             std::pair{"07", "CLOSE"}, std::pair{"08", "CLOSE_WAIT"}, std::pair{"09", "LAST_ACK"},
             std::pair{"0A", "LISTEN"}, std::pair{"0B", "CLOSING"},
         }) {
        SCOPED_TRACE(state);
        mockProc.createSocketTable(pid, "tcp", std::string(header) + "   0: 00000000:01BB 00000000:0000 " + code +
            " 00000000:00000000 00:00000000 00000000 500 0 1000\n");
        ProcessFilter filter;
        filter.networkConnectionFilter.emplace().state = state;
        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches.has_value());
        EXPECT_EQ(matches->size(), 1U);
    }
}

TEST_F(SocketTableTest, ListsTheTablesInOrder) {
    constexpr int inode = 1000;
    const std::string anyIpv6 = "00000000000000000000000000000000:";
    const auto row = [&](const std::string& any, int number) {
        return std::string(header) + "   0: " + any + "01BB " + any +
            "0000 07 00000000:00000000 00:00000000 00000000 500 0 " + std::to_string(number) + "\n";
    };
    mockProc.createFdDir(pid, {{socketFd + 1, "socket:[1001]"}, {socketFd + 2, "socket:[1002]"}, {socketFd + 3, "socket:[1003]"}});
    mockProc.createSocketTable(pid, "udp6", row(anyIpv6, inode));
    mockProc.createSocketTable(pid, "udp", row("00000000:", inode + 1));
    mockProc.createSocketTable(pid, "tcp6", row(anyIpv6, inode + 2));
    mockProc.createSocketTable(pid, "tcp", row("00000000:", inode + 3));

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    std::vector<std::string> protocols;
    for (const auto& connection : *result) protocols.push_back(connection.protocol);
    EXPECT_EQ(protocols, (std::vector<std::string>{"TCP", "TCP6", "UDP", "UDP6"}));
}

TEST_F(SocketTableTest, DecodesConnectedAndUnconnectedUdpStates) {
    constexpr const char* peer = littleEndian ? "010200C0:0050" : "C0000201:0050";
    mockProc.createFdDir(pid, {{socketFd + 1, "socket:[1001]"}});
    mockProc.createSocketTable(pid, "udp", std::string(header) +
        "   0: 00000000:14E9 " + peer + " 01 00000000:00000000 00:00000000 00000000 500 0 1000\n"
        "   1: 00000000:14EA 00000000:0000 07 00000000:00000000 00:00000000 00000000 500 0 1001\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2U);
    EXPECT_EQ(result->front().state, "ESTABLISHED");
    EXPECT_EQ(result->front().remoteAddress, "192.0.2.1");
    EXPECT_EQ(result->front().addressFamily, AddressFamily::iPv4);
    EXPECT_EQ(result->back().state, "UNCONN");
    EXPECT_EQ(result->back().remoteAddress, "*");
    EXPECT_EQ(result->back().remotePort, 0U);
}

TEST_F(SocketTableTest, DecodesUdp6WithItsKind) {
    constexpr const char* local = littleEndian ? "B80D0120000000000000000001000000"
                                               : "20010DB8000000000000000000000001";
    constexpr const char* peer = littleEndian ? "B80D0120000000000000000002000000"
                                              : "20010DB8000000000000000000000002";
    mockProc.createFdDir(pid, {{socketFd + 1, "socket:[1001]"}});
    mockProc.createSocketTable(pid, "udp6", std::string(header) +
        "   0: " + local + ":14E9 00000000000000000000000000000000:0000 07 "
        "00000000:00000000 00:00000000 00000000 500 0 1000\n"
        "   1: " + local + ":14EA " + peer + ":0050 01 00000000:00000000 00:00000000 00000000 500 0 1001\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2U);
    for (const auto& conn : *result) {
        EXPECT_EQ(conn.protocol, "UDP6");
        EXPECT_EQ(conn.addressFamily, AddressFamily::iPv6);
        EXPECT_EQ(conn.socketType, SocketType::udp);
        EXPECT_EQ(conn.localAddress, "2001:db8::1");
    }
    EXPECT_EQ(result->front().localPort, 5353U);
    EXPECT_EQ(result->front().remoteAddress, "*");
    EXPECT_EQ(result->front().remotePort, 0U);
    EXPECT_EQ(result->front().state, "UNCONN");
    EXPECT_EQ(result->back().localPort, 5354U);
    EXPECT_EQ(result->back().remoteAddress, "2001:db8::2");
    EXPECT_EQ(result->back().remotePort, 80U);
    EXPECT_EQ(result->back().state, "ESTABLISHED");

    ProcessFilter filter;
    auto& netFilter = filter.networkConnectionFilter.emplace();
    netFilter.socketType = SocketType::udp;
    netFilter.addressFamily = AddressFamily::iPv6;
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    ASSERT_EQ(matches->size(), 1U);
    EXPECT_EQ(matches->front().pid, pid);

    netFilter.addressFamily = AddressFamily::iPv4;
    const auto wrongFamily = analyzer.queryProcesses(filter);
    ASSERT_TRUE(wrongFamily.has_value());
    EXPECT_TRUE(wrongFamily->empty());
}

class SocketNamespaceTest : public ::testing::Test {
protected:
    static constexpr int firstPid = 100;
    static constexpr int secondPid = 200;
    static constexpr int socketFd = 3;
    static constexpr uint16_t httpsPort = 443;
    static constexpr uint16_t httpPort = 80;

    MockProc mockProc{"mock_proc_socket_namespace"};
    ProcessAnalyzer analyzer{mockProc.getPath()};
    ProcessFilter filter;

    void SetUp() override {
        mockProc.buildProcess(firstPid).withName("first")
            .withFd(socketFd, "socket:[1001]").withFd(socketFd + 1, "socket:[1001]").create();
        mockProc.buildProcess(secondPid).withName("second").withFd(socketFd, "socket:[1002]").create();
        mockProc.createSymlinkAt("net", "100/net");
        mockProc.createSocketTable(firstPid, "tcp",
            "header\n"
            "0: 00000000:01BB 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1001\n"
            "1: 00000000:01BB 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1002\n");
        filter.networkConnectionFilter.emplace().localPort = httpsPort;
    }

    void expectPids(const char* search, const std::vector<int>& expected) const {
        SCOPED_TRACE(search);
        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches.has_value());
        std::vector<int> pids;
        for (const auto& match : *matches) pids.push_back(match.pid);
        EXPECT_EQ(pids, expected);

        pids.clear();
        for (const auto& match : analyzer.streamQueryProcesses(filter)) pids.push_back(match.pid);
        EXPECT_EQ(pids, expected);
    }
};

TEST_F(SocketNamespaceTest, FiltersSharedTablesBySocketAndOwner) {
    constexpr int earlyPlainPid = 50;
    constexpr int plainPid = 300;
    for (const int pid : {earlyPlainPid, plainPid}) {
        mockProc.buildProcess(pid).withName("plain").withFd(socketFd, "pipe:[1001]").create();
        mockProc.createSymlinkAt(std::to_string(pid) + "/net", "../100/net");
    }
    mockProc.createFdDir(secondPid, {{socketFd, "socket:[1003]"}});
    const std::string peer = littleEndian ? "B80D0120000000000000000002000000" : "20010DB8000000000000000000000002";
    mockProc.createSocketTable(firstPid, "udp6",
        "header\n0: 00000000000000000000000000000000:0050 " + peer + ":0035 01 0 0 0 500 0 1003\n");
    mockProc.createSymlinkAt("200/net/tcp", "../../100/net/tcp");
    mockProc.createSymlinkAt("200/net/udp6", "../../100/net/udp6");
    for (const int pid : {earlyPlainPid, firstPid, secondPid, plainPid}) {
        mockProc.createSymlinkAt(std::to_string(pid) + "/ns/net", "net:[4026531840]");
    }

    expectPids("local port 443", {firstPid});
    filter.networkConnectionFilter->localPort = httpPort;
    expectPids("local port 80", {secondPid});
    filter.networkConnectionFilter.emplace();
    expectPids("any connection", {firstPid, secondPid});
    filter.networkConnectionFilter.emplace().addressFamily = AddressFamily::iPv6;
    expectPids("IPv6", {secondPid});
    filter.networkConnectionFilter.emplace().socketType = SocketType::udp;
    expectPids("UDP", {secondPid});
    filter.networkConnectionFilter->state = "ESTABLISHED";
    expectPids("connected UDP", {secondPid});
}

TEST_F(SocketNamespaceTest, UsesSeparateTablesWithDistinctOrMissingNamespaceLinks) {
    mockProc.createSocketTable(secondPid, "tcp",
        "header\n0: 00000000:0050 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1002\n");

    for (const bool withLinks : {false, true}) {
        SCOPED_TRACE(withLinks);
        if (withLinks) {
            mockProc.createSymlinkAt("100/ns/net", "net:[4026531840]");
            mockProc.createSymlinkAt("200/ns/net", "net:[4026531841]");
        }
        for (const auto& [pid, port] : {std::pair{firstPid, httpsPort}, std::pair{secondPid, httpPort}}) {
            const auto result = analyzer.getNetworkConnections(pid);
            ASSERT_TRUE(result.has_value());
            ASSERT_EQ(result->size(), 1U);
            EXPECT_EQ(result->front().localPort, port);
        }

        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches.has_value());
        ASSERT_EQ(matches->size(), 1U);
        EXPECT_EQ(matches->front().pid, firstPid);
    }
}

TEST_F(SocketNamespaceTest, FindsSocketsPassedOnFromOurNamespace) {
    // The first process is this program. Another one, with a namespace of its own, got socket 1002 from here.
    constexpr int passedOnPid = 50;
    mockProc.buildProcess(passedOnPid).withName("passed on").create();
    mockProc.createFdDir(passedOnPid, {
        {socketFd, "socket:[1002]"}, {socketFd + 1, "socket:[1005]"},
        {socketFd + 2, "socket:[1003]"}, {socketFd + 3, "socket:[1004]"},
    });
    mockProc.createSocketTable(passedOnPid, "tcp",
        "header\n"
        "0: 00000000:0050 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1004\n"
        "1: 00000000:0051 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1003\n"
        "2: 00000000:0052 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1005\n"
        "3: 00000000:01BB 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1006\n");
    mockProc.createSymlinkAt("50/ns/net", "net:[4026531841]");
    mockProc.createSymlinkAt("100/ns/net", "net:[4026531840]");
    mockProc.createSymlinkAt("self", "100");

    const auto result = analyzer.getNetworkConnections(passedOnPid);
    ASSERT_TRUE(result.has_value());
    std::vector<uint16_t> ports;
    for (const auto& connection : *result) ports.push_back(connection.localPort);
    ASSERT_EQ(ports, (std::vector<uint16_t>{httpPort, httpPort + 1, httpPort + 2, httpsPort}));
    // The first process listens on the same port with socket 1001.
    EXPECT_EQ(result->back().inode, 1002U);

    // The local listener on 443 belongs to someone else, so the search must continue in our namespace.
    expectPids("passed socket", {passedOnPid, firstPid});

    ASSERT_TRUE(fs::remove(analyzer.getProcPath() / "100/net/udp"));
    const auto missing = analyzer.getNetworkConnections(passedOnPid);
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error(), utils::make_error_code(utils::UtilsError::fileNotFound));
}

TEST_F(SocketNamespaceTest, StreamReadsOldTablesAgain) {
    constexpr int thirdPid = 300;
    mockProc.buildProcess(thirdPid).withName("third").withFd(socketFd, "socket:[1003]").create();
    for (const int pid : {firstPid, secondPid}) {
        mockProc.createSymlinkAt(std::to_string(pid) + "/ns/net", "net:[4026531840]");
    }
    mockProc.createSymlinkAt("self", "200");
    filter.networkConnectionFilter->localPort = httpPort;
    // One wait leaves the tables young enough, both together make them too old.
    filter.customPredicate = [](const ProcessInfo& process) {
        constexpr std::chrono::milliseconds wait{60};
        if (process.pid != firstPid) std::this_thread::sleep_for(wait);
        return true;
    };
    // The only match is a socket that is opened after the first process was read. The third process
    // gets it from our namespace, or opens it in the same one.
    for (const auto& [link, tablePid] : {std::pair{"net:[4026531841]", secondPid}, std::pair{"net:[4026531840]", thirdPid}}) {
        SCOPED_TRACE(link);
        mockProc.createSymlinkAt("300/ns/net", link);
        mockProc.createSocketTable(tablePid, "tcp",
            "header\n0: 00000000:0050 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1003\n");
        std::vector<int> pids;
        for (const auto& match : analyzer.streamQueryProcesses(filter)) pids.push_back(match.pid);
        EXPECT_EQ(pids, std::vector{thirdPid});
    }
}

TEST_F(SocketNamespaceTest, StreamRefreshesTablesAfterCallerPauses) {
    mockProc.createSymlinkAt("100/ns/net", "net:[4026531840]");
    mockProc.createSymlinkAt("200/ns/net", "net:[4026531840]");
    mockProc.createFdDir(secondPid, {{socketFd, "socket:[1003]"}});
    // It holds the socket of the first process, which the new tables no longer have.
    mockProc.buildProcess(300).withName("late").withFd(socketFd, "socket:[1001]").create();
    mockProc.createSymlinkAt("300/ns/net", "net:[4026531840]");
    mockProc.createSocketTable(300, "tcp", "header\n");

    std::vector<int> pids;
    for (const auto& match : analyzer.streamQueryProcesses(filter)) {
        pids.push_back(match.pid);
        if (match.pid != firstPid) continue;
        mockProc.createSocketTable(secondPid, "tcp",
            "header\n0: 00000000:01BB 00000000:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1003\n");
        constexpr std::chrono::milliseconds wait{150};
        std::this_thread::sleep_for(wait);
    }
    EXPECT_EQ(pids, (std::vector{firstPid, secondPid}));
}

TEST_F(SocketNamespaceTest, StopsAfterTheLastWantedSocket) {
    // Our own tables are missing, but those of the process hold its only socket.
    mockProc.createSymlinkAt("100/ns/net", "net:[4026531841]");
    mockProc.createSymlinkAt("self/ns/net", "net:[4026531840]");
    const auto connections = analyzer.getNetworkConnections(firstPid);
    ASSERT_TRUE(connections.has_value());
    EXPECT_EQ(connections->size(), 1U);

    // A filter needs no other descriptor after a match, so these unreadable ones do not matter.
    mockProc.createProcFile(firstPid, "fd/5", "");
    mockProc.createProcFile(firstPid, "fd/6", "");
    const auto first = *fs::directory_iterator(analyzer.getProcPath() / "100/fd");
    if (!first.is_symlink()) mockProc.createSymlinkAt("100/fd" / first.path().filename(), "socket:[1001]");

    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    ASSERT_EQ(matches->size(), 1U);
    EXPECT_EQ(matches->front().pid, firstPid);
}

TEST_F(SocketNamespaceTest, OpensEachSharedTableOncePerQuery) {
    // The tables of a namespace are worth reading only for a process with sockets.
    for (const std::string pid : {"300", "301"}) {
        mockProc.buildProcess(std::stoi(pid)).withName("plain").withFd(socketFd, "pipe:[1001]").create();
        mockProc.createSymlinkAt(pid + "/net", "../100/net");
    }
    mockProc.createSymlinkAt("301/ns/net", "net:[4026531842]");
    mockProc.createSymlinkAt("100/ns/net", "net:[4026531840]");
    mockProc.createSymlinkAt("200/ns/net", "net:[4026531840]");
    // Sockets passed on to another namespace are looked up in the same tables, before and after our own.
    for (const int passedOnPid : {50, 400}) {
        mockProc.buildProcess(passedOnPid).withName("passed on").withFd(socketFd, "socket:[1002]").create();
        mockProc.createSymlinkAt(std::to_string(passedOnPid) + "/ns/net", "net:[4026531841]");
    }
    mockProc.createSymlinkAt("self", "100");
    mockProc.createSocketTable(firstPid, "tcp6",
        "header\n"
        "0: 00000000000000000000000000000000:01BB 00000000000000000000000000000000:0035 06 0 0 0 0 0 0\n");
    mockProc.createSocketTable(firstPid, "udp6", "");

    const utils::ScopedFd notifications(::inotify_init1(IN_NONBLOCK | IN_CLOEXEC));
    if (notifications.get() < 0) GTEST_SKIP() << "No inotify instance is free";
    const auto watchTable = [&](const char* protocol) {
        const auto path = fs::path("100/net") / protocol;
        mockProc.createSymlinkAt(fs::path("200/net") / protocol, "../.." / path);
        // Close events keep consecutive opens from being coalesced.
        const int watch = ::inotify_add_watch(notifications.get(), (analyzer.getProcPath() / path).c_str(),
                                              IN_OPEN | IN_CLOSE_NOWRITE);
        EXPECT_GE(watch, 0);
        return watch;
    };
    const int tcp = watchTable("tcp");
    const int tcp6 = watchTable("tcp6");
    const int udp = watchTable("udp");
    const int udp6 = watchTable("udp6");
    const std::multiset watches{tcp, tcp6, udp, udp6};

    const auto opened = [&] {
        std::multiset<int> opens;
        inotify_event event{};
        while (::read(notifications.get(), &event, sizeof(event)) == static_cast<ssize_t>(sizeof(event))) {
            if ((event.mask & IN_OPEN) != 0U) opens.insert(event.wd);
        }
        return opens;
    };

    const auto checkQuery = [&](size_t count, const std::multiset<int>& expected) {
        std::multiset<int> opens;
        for (int attempt = 0; attempt < 5; ++attempt) {
            const auto matches = analyzer.queryProcesses(filter);
            ASSERT_TRUE(matches.has_value());
            EXPECT_EQ(matches->size(), count);
            opens = opened();
            // A search of the temporary folder can also open the tables and descriptor folders.
            if (opens.size() <= expected.size()) break;
        }
        EXPECT_EQ(opens, expected);
    };
    checkQuery(4, watches);

    // A slow stream may read them again.
    constexpr std::chrono::milliseconds maxTableAge{100};
    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(std::ranges::distance(analyzer.streamQueryProcesses(filter)), 4);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_TRUE(opened() == watches || elapsed > maxTableAge);

    // Nor are our own tables searched twice for a socket that they do not list.
    mockProc.createFdDir(firstPid, {{socketFd + 2, "socket:[1006]"}});
    const auto connections = analyzer.getNetworkConnections(firstPid);
    ASSERT_TRUE(connections.has_value());
    EXPECT_EQ(connections->size(), 1U);
    EXPECT_EQ(opened(), watches);

    // A failed UDP lookup must not force the next process to read TCP again.
    constexpr int partialPid = 40;
    mockProc.buildProcess(partialPid).withName("partial").withFd(socketFd, "socket:[1001]").create();
    mockProc.createSymlinkAt("40/ns/net", "net:[4026531840]");
    mockProc.createSymlinkAt("40/net/tcp", "../../100/net/tcp");
    mockProc.createSymlinkAt("40/net/tcp6", "../../100/net/tcp6");
    mockProc.createSymlinkAt("40/net/udp6", "../../100/net/udp6");
    ASSERT_TRUE(fs::remove(analyzer.getProcPath() / "40/net/udp"));
    checkQuery(4, watches);

    // Without a match, only the first process of each namespace has its descriptors listed.
    std::multiset<int> listed;
    for (const int pid : {partialPid, 50, firstPid, secondPid, 400}) {
        const auto path = analyzer.getProcPath() / std::to_string(pid) / "fd";
        const int watch = ::inotify_add_watch(notifications.get(), path.c_str(), IN_OPEN | IN_CLOSE_NOWRITE);
        ASSERT_GE(watch, 0);
        if (pid <= 50) listed.insert(watch);
    }
    const auto checkMiss = [&](std::multiset<int> expected) {
        expected.insert(listed.begin(), listed.end());
        checkQuery(0, expected);
    };
    auto& criteria = *filter.networkConnectionFilter;
    criteria.localPort = httpPort;
    checkMiss(watches);
    criteria.socketType = SocketType::tcp;
    criteria.addressFamily = AddressFamily::iPv4;
    checkMiss({tcp});
    criteria.addressFamily = AddressFamily::iPv6;
    checkMiss({tcp6});
    criteria.socketType = SocketType::udp;
    checkMiss({udp6});
    criteria.addressFamily = AddressFamily::iPv4;
    checkMiss({udp});
    criteria.state = "LISTEN";
    checkMiss({});
    criteria.socketType.reset();
    criteria.addressFamily.reset();
    checkMiss({tcp, tcp6});
    criteria.state = "CLOSE";
    checkMiss({tcp, tcp6});
    criteria.localPort.reset();
    criteria.state = "TIME_WAIT"; // Nobody holds the one in the table.
    checkMiss({tcp, tcp6});
    criteria.state = "UNCONN";
    checkMiss({udp, udp6});
    criteria.state = "ESTABLISHED";
    checkMiss(watches);
    criteria.state = "UNKNOWN";
    checkMiss(watches);
}

TEST_F(SocketNamespaceTest, UnreadableTableFailsLookupAndSkipsProcess) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can read locked files";
    mockProc.createSocketTable(firstPid, "tcp6", "");
    mockProc.createSymlinkAt("200/net/tcp", "../../100/net/tcp");
    const ScopedPermissionsGuard locked(analyzer.getProcPath() / "100/net/tcp6", fs::perms::none);

    const auto result = analyzer.getNetworkConnections(firstPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    ASSERT_EQ(matches->size(), 1U);
    EXPECT_EQ(matches->front().pid, secondPid);
}

TEST_F(SocketNamespaceTest, SkipsMissingIpv6TablesButRequiresUdp) {
    const auto result = analyzer.getNetworkConnections(firstPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    ASSERT_TRUE(fs::remove(analyzer.getProcPath() / "100/net/udp"));
    const auto missing = analyzer.getNetworkConnections(firstPid);
    ASSERT_FALSE(missing.has_value());
    EXPECT_EQ(missing.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    auto& criteria = filter.networkConnectionFilter.emplace();
    expectPids("all protocols", {});
    criteria.socketType = SocketType::tcp;
    expectPids("TCP without a namespace link", {firstPid});
}

TEST_F(SocketNamespaceTest, ProcessThatEndsDuringTheReadHidesNoIpv6Socket) {
    mockProc.createSymlinkAt("100/ns/net", "net:[4026531840]");
    mockProc.createSymlinkAt("200/ns/net", "net:[4026531840]");
    mockProc.createSocketTable(secondPid, "tcp6",
        "header\n"
        "0: 00000000000000000000000000000000:01BB 00000000000000000000000000000000:0000 0A "
        "00000000:00000000 00:00000000 00000000 500 0 1002\n");
    const auto first = analyzer.getProcPath() / std::to_string(firstPid);
    ASSERT_TRUE(fs::remove(first / "net/tcp"));
    ASSERT_EQ(::mkfifo((first / "net/tcp").c_str(), 0600), 0);
    const std::jthread ending([&] {
        const std::ofstream table(first / "net/tcp"); // Opens when the first process is read and ends that read when it closes.
        fs::remove(first / "ns/net");
    });

    const auto matches = analyzer.queryProcesses(filter);
    ASSERT_TRUE(matches.has_value());
    ASSERT_EQ(matches->size(), 1U);
    EXPECT_EQ(matches->front().pid, secondPid);
}

TEST_F(SocketNamespaceTest, ProcessThatMovesDuringTheReadHidesNoOtherSocket) {
    const auto first = analyzer.getProcPath() / std::to_string(firstPid);
    mockProc.createSocketTable(firstPid, "tcp", "header\n");
    for (const std::string protocol : {"tcp6", "tcp"}) {
        SCOPED_TRACE(protocol);
        for (const int pid : {firstPid, secondPid}) {
            mockProc.createSymlinkAt(std::to_string(pid) + "/ns/net", "net:[4026531840]");
        }
        const std::string address(protocol == "tcp6" ? 32 : 8, '0');
        mockProc.createSocketTable(secondPid, protocol, std::format(
            "header\n0: {0}:01BB {0}:0000 0A 00000000:00000000 00:00000000 00000000 500 0 1002\n", address));
        const auto table = first / "net" / protocol;
        fs::remove(table);
        ASSERT_EQ(::mkfifo(table.c_str(), 0600), 0);
        const std::jthread moving([&] {
            std::ofstream moved(table); // Opens when the first process is read and ends that read when it closes.
            fs::remove(first / "ns/net");
            fs::create_symlink("net:[4026531841]", first / "ns/net");
            moved << "header\n";
        });

        const auto matches = analyzer.queryProcesses(filter);
        ASSERT_TRUE(matches.has_value());
        ASSERT_EQ(matches->size(), 1U);
        EXPECT_EQ(matches->front().pid, secondPid);
        fs::remove(table);
        mockProc.createSocketTable(secondPid, protocol, "header\n");
    }
}

TEST(NetworkDescriptorAccessTest, LockedFdFolderReturnsPermissionDenied) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    constexpr int kLockedPid = 500;
    MockProc mockProc("mock_proc_net_locked_fd");
    const auto fdDir = std::filesystem::path(std::to_string(kLockedPid)) / "fd";
    mockProc.createDirectoryAt(fdDir);
    ProcessAnalyzer analyzer(mockProc.getPath());
    std::filesystem::permissions(analyzer.getProcPath() / fdDir, std::filesystem::perms::none);

    auto result = analyzer.getNetworkConnections(kLockedPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerPermissionDenied));
}

TEST(NetworkDescriptorAccessTest, MissingFdFolderReturnsProcessNotFound) {
    constexpr int kMissingFdPid = 501;
    MockProc mockProc("mock_proc_net_missing_fd");
    mockProc.createDirectoryAt(std::to_string(kMissingFdPid));
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getNetworkConnections(kMissingFdPid);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::analyzerProcessNotFound));
}

TEST(NetworkDescriptorAccessTest, ReportsALinkThatCannotBeRead) {
    // The folder of a process with more rights can be listed, but its links cannot be read.
    constexpr int kUnreadablePid = 503;
    MockProc mockProc("mock_proc_net_unreadable_link");
    mockProc.createProcFile(kUnreadablePid, "fd/3", "");
    EXPECT_EQ(ProcessAnalyzer(mockProc.getPath()).getNetworkConnections(kUnreadablePid),
              std::unexpected(std::make_error_code(std::errc::invalid_argument)));
}

TEST(NetworkDescriptorAccessTest, EmptyReadableFdFolderReturnsEmpty) {
    constexpr int kEmptyFdPid = 502;
    MockProc mockProc("mock_proc_net_empty_fd");
    mockProc.createDirectoryAt(std::filesystem::path(std::to_string(kEmptyFdPid)) / "fd");
    ProcessAnalyzer analyzer(mockProc.getPath());

    auto result = analyzer.getNetworkConnections(kEmptyFdPid);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->empty());
}

TEST(NetworkDescriptorAccessTest, NetworkFilterSkipsProcessWithLockedFdFolder) {
    if (geteuid() == 0) GTEST_SKIP() << "Root can access locked directories";

    constexpr pid_t kLockedPid = 600;
    constexpr pid_t kMatchPid = 601;
    constexpr int kSocketFd = 10;
    constexpr uint16_t kPort = 8080; // 0x1F90

    MockProc mockProc("mock_proc_net_filter_locked_fd");
    mockProc.buildProcess(kLockedPid).withName("locked").withParent(1).create();
    const auto lockedFdDir = std::filesystem::path(std::to_string(kLockedPid)) / "fd";
    mockProc.createDirectoryAt(lockedFdDir);
    std::filesystem::permissions(std::filesystem::path(mockProc.getPath()) / lockedFdDir,
                                 std::filesystem::perms::none);

    mockProc.buildProcess(kMatchPid).withName("match").withParent(1)
        .withFd(kSocketFd, "socket:[12345]").create();
    mockProc.createSocketTable(kMatchPid, "tcp", loopbackTcpTable());

    ProcessAnalyzer analyzer(mockProc.getPath());
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria netCrit;
    netCrit.localPort = kPort;
    filter.networkConnectionFilter = netCrit;

    auto queryResult = analyzer.queryProcesses(filter);
    ASSERT_TRUE(queryResult.has_value());
    ASSERT_EQ(queryResult->size(), 1U);
    EXPECT_EQ(queryResult->front().pid, kMatchPid);

    std::vector<pid_t> streamed;
    for (const auto& info : analyzer.streamQueryProcesses(filter)) {
        streamed.push_back(info.pid);
    }
    EXPECT_EQ(streamed, (std::vector<pid_t>{kMatchPid}));
}
