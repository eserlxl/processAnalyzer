// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "analyzer/core.h"
#include "analyzer/network_model.h"
#include "utils/testing_framework.h" // For MockProc

#include <array>
#include <bit>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

// Test suite for ProcessAnalyzer::getNetworkConnections. The analyzer collects
// the socket inodes referenced by a process's open fds, then matches them
// against the inode column of /proc/net/{tcp,tcp6,udp,udp6}.
class GetNetworkConnectionsTest : public ::testing::Test {
protected:
    ProcessAnalyzer analyzer;
    std::filesystem::path originalProcPath;
    std::unique_ptr<MockProc> mockProc;

    static constexpr int kSocketFd = 10;
    static constexpr int kMatchingPid = 100;
    static constexpr int kNonMatchingPid = 200;
    static constexpr uint16_t kExpectedLocalPort = 8080;  // 0x1F90
    static constexpr uint16_t kExpectedRemotePort = 80;   // 0x0050

    GetNetworkConnectionsTest() : analyzer("/proc") {}

    void SetUp() override {
        mockProc = std::make_unique<MockProc>("mock_proc_net_conn_test");
        originalProcPath = analyzer.getProcPath();
        analyzer.setProcPath(mockProc->getPath());
        mockProc->createDirectoryAt("net");

        // A process owning a socket fd whose inode (12345) appears in net/tcp.
        mockProc->buildProcess(kMatchingPid).withName("netproc").withParent(1)
            .withFd(kSocketFd, "socket:[12345]").create();
        // A process whose socket inode (99999) is absent from net/tcp.
        mockProc->buildProcess(kNonMatchingPid).withName("lonely").withParent(1)
            .withFd(kSocketFd, "socket:[99999]").create();

        // /proc/net/tcp: a header line followed by one ESTABLISHED connection
        // (local 127.0.0.1:8080, remote 127.0.0.1:80) owned by inode 12345.
        const std::string tcpContent =
            "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
            "   0: 0100007F:1F90 0100007F:0050 01 00000000:00000000 00:00000000 00000000  1000        0 12345 1 0000000000000000 100 0 0 10 0\n";
        mockProc->createFileAt("net/tcp", tcpContent);
    }

    void TearDown() override {
        mockProc.reset();
        analyzer.setProcPath(originalProcPath);
    }
};

TEST_F(GetNetworkConnectionsTest, ParsesMatchingTcpConnection) {
    auto result = analyzer.getNetworkConnections(kMatchingPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);

    const NetworkConnection& conn = result.value().front();
    EXPECT_EQ(conn.protocol, "TCP");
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

// Standalone test for UDP protocol parsing — verifies net/udp is read and that
// the matched connection reports protocol "UDP".
TEST(GetNetworkConnectionsUdp, ParsesMatchingUdpConnection) {
    constexpr int kUdpPid = 300;
    constexpr int kUdpSocketFd = 5;
    constexpr uint16_t kUdpLocalPort = 5353;  // 0x14E9

    MockProc mockProc("mock_proc_net_conn_udp_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.createDirectoryAt("net");
    mockProc.buildProcess(kUdpPid).withName("udpproc").withParent(1)
        .withFd(kUdpSocketFd, "socket:[55555]").create();

    // /proc/net/udp: one entry on port 5353 (0x14E9) owned by inode 55555.
    const std::string udpContent =
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000:14E9 00000000:0000 07 00000000:00000000 00:00000000 00000000  1000        0 55555 2 0000000000000000\n";
    mockProc.createFileAt("net/udp", udpContent);

    auto result = analyzer.getNetworkConnections(kUdpPid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().protocol, "UDP");
    EXPECT_EQ(result.value().front().localPort, kUdpLocalPort);
}

// Standalone test for TCP6 protocol — verifies net/tcp6 is read and that the matched
// connection reports protocol "TCP6" with the expected local port.
TEST(GetNetworkConnectionsTcp6, ParsesTcp6Connection) {
    constexpr int kTcp6Pid = 400;
    constexpr int kTcp6SocketFd = 7;
    constexpr uint16_t kTcp6LocalPort = 9000; // 0x2328

    MockProc mockProc("mock_proc_net_conn_tcp6_test");
    ProcessAnalyzer analyzer(mockProc.getPath());

    mockProc.createDirectoryAt("net");
    mockProc.buildProcess(kTcp6Pid).withName("tcp6proc").withParent(1)
        .withFd(kTcp6SocketFd, "socket:[88888]").create();

    // /proc/net/tcp6: ::1:9000 in LISTEN state, inode 88888.
    // IPv6 ::1 encodes as 00000000000000000000000001000000 (4 LE uint32 words).
    const std::string tcp6Content =
        "  sl  local_address                         remote_address                        st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 00000000000000000000000001000000:2328 00000000000000000000000000000000:0000 0A 00000000:00000000 00:00000000 00000000  1000        0 88888 1 0000000000000000 100 0 0 10 0\n";
    mockProc.createFileAt("net/tcp6", tcp6Content);

    auto result = analyzer.getNetworkConnections(kTcp6Pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result.value().size(), 1U);
    EXPECT_EQ(result.value().front().protocol, "TCP6");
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
        mockProc.createDirectoryAt("net");
        mockProc.buildProcess(pid).withName("netproc").withParent(1)
            .withFd(socketFd, "socket:[1000]").create();
    }
};

TEST_F(SocketTableTest, IgnoresInodeMatchInUidField) {
    mockProc.createFileAt("net/tcp", std::string(header) +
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
        mockProc.createFileAt("net/tcp", (std::string(header) + brokenRow).append(validRow));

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
    constexpr bool littleEndian = std::endian::native == std::endian::little;
    constexpr const char* localEndpoint = littleEndian ? "B80D012078563412EFCDAB9004030201:01BB"
                                                      : "20010DB81234567890ABCDEF01020304:01BB";
    constexpr const char* remoteEndpoint = littleEndian ? "0000000000000000FFFF0000010200C0:0050"
                                                       : "00000000000000000000FFFFC0000201:0050";
    mockProc.createFileAt("net/tcp6", std::string(header) +
        "   0: " + localEndpoint + " " + remoteEndpoint +
        " 01 00000000:00000000 00:00000000 00000000 500 0 1000\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 1U);
    EXPECT_EQ(result->front().localAddress, "2001:db8:1234:5678:90ab:cdef:102:304");
    EXPECT_EQ(result->front().remoteAddress, "::ffff:192.0.2.1");
    EXPECT_EQ(result->front().addressFamily, AddressFamily::iPv6);
}

TEST_F(SocketTableTest, DecodesConnectedAndUnconnectedUdpStates) {
    constexpr const char* peer = std::endian::native == std::endian::little ? "010200C0:0050"
                                                                         : "C0000201:0050";
    mockProc.createFileAt("net/udp", std::string(header) +
        "   0: 00000000:14E9 " + peer + " 01 00000000:00000000 00:00000000 00000000 500 0 1000\n"
        "   1: 00000000:14EA 00000000:0000 07 00000000:00000000 00:00000000 00000000 500 0 1000\n");

    const auto result = analyzer.getNetworkConnections(pid);
    ASSERT_TRUE(result.has_value());
    ASSERT_EQ(result->size(), 2U);
    EXPECT_EQ(result->front().state, "ESTABLISHED");
    EXPECT_EQ(result->front().remoteAddress, "192.0.2.1");
    EXPECT_EQ(result->back().state, "UNCONN");
    EXPECT_EQ(result->back().remoteAddress, "*");
    EXPECT_EQ(result->back().remotePort, 0U);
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
    mockProc.createDirectoryAt("net");
    mockProc.createFileAt(
        "net/tcp",
        "  sl  local_address rem_address   st tx_queue rx_queue tr tm->when retrnsmt   uid  timeout inode\n"
        "   0: 0100007F:1F90 0100007F:0050 01 00000000:00000000 00:00000000 00000000  1000        0 12345 1 0000000000000000 100 0 0 10 0\n");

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
