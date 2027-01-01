// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include <gtest/gtest.h>

#include "analyzer/internal/filter_helpers.h"
#include "analyzer/process_model.h"
#include "analyzer/network_model.h"

#include <array>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

using namespace process_analyzer;

namespace {

constexpr pid_t kProcPid = 100;
constexpr pid_t kProcPpid = 1;
constexpr uid_t kProcUid = 1000;
constexpr long kProcThreads = 8;
constexpr long long kProcRssKb = 4096;
constexpr long long kProcVmKb = 8192;
constexpr uint16_t kHttpsRemotePort = 443;
constexpr uint16_t kSshPort = 22;
constexpr uint16_t kAltHttpPort = 8080;
constexpr uint16_t kUnusedPort = 9999;

ProcessInfo makeProcess() {
    ProcessInfo p;
    p.pid = kProcPid;
    p.ppid = kProcPpid;
    p.uid = kProcUid;
    p.uidKnown = true;
    p.username = "alice";
    p.name = "firefox";
    p.state = "S";
    p.cmdline = "/usr/bin/firefox --no-remote";
    p.executablePath = "/usr/bin/firefox";
    p.currentWorkingDirectory = "/home/alice";
    p.threadCount = kProcThreads;
    p.residentMemoryKB = kProcRssKb;
    p.virtualMemoryKB = kProcVmKb;
    p.priority = 0;
    return p;
}

NetworkConnection makeConn(uint16_t localPort, const std::string& state,
                           SocketType socketType, AddressFamily addressFamily,
                           const std::string& remoteAddr) {
    NetworkConnection c;
    c.localAddress = "127.0.0.1";
    c.remoteAddress = remoteAddr;
    c.localPort = localPort;
    c.remotePort = kHttpsRemotePort;
    c.state = state;
    c.socketType = socketType;
    c.addressFamily = addressFamily;
    return c;
}

} // namespace

// --- passesStaticFilters ---------------------------------------------------

TEST(FilterHelpersTest, EmptyFilterPasses) {
    EXPECT_TRUE(Internal::passesStaticFilters(ProcessFilter{}, makeProcess()));
}

TEST(FilterHelpersTest, PidFilterMatchAndNonMatch) {
    ProcessFilter filter;
    filter.pidFilter = kProcPid;
    EXPECT_TRUE(Internal::passesStaticFilters(filter, makeProcess()));

    filter.pidFilter = kProcPpid;
    EXPECT_FALSE(Internal::passesStaticFilters(filter, makeProcess()));
}

TEST(FilterHelpersTest, NameContainsHitAndMiss) {
    ProcessFilter hit;
    hit.nameContains = "fire";
    EXPECT_TRUE(Internal::passesStaticFilters(hit, makeProcess()));

    ProcessFilter miss;
    miss.nameContains = "chrome";
    EXPECT_FALSE(Internal::passesStaticFilters(miss, makeProcess()));
}

TEST(FilterHelpersTest, ExecutablePathContainsHitAndMiss) {
    ProcessFilter hit;
    hit.executablePathContains = "/usr/bin";
    EXPECT_TRUE(Internal::passesStaticFilters(hit, makeProcess()));

    ProcessFilter miss;
    miss.executablePathContains = "/sbin";
    EXPECT_FALSE(Internal::passesStaticFilters(miss, makeProcess()));
}

TEST(FilterHelpersTest, ExecutablePathRegexHitAndMiss) {
    ProcessFilter hit;
    hit.executablePathRegex = std::regex("^/usr/bin/.*fox$");
    EXPECT_TRUE(Internal::passesStaticFilters(hit, makeProcess()));

    ProcessFilter miss;
    miss.executablePathRegex = std::regex("^/opt/");
    EXPECT_FALSE(Internal::passesStaticFilters(miss, makeProcess()));
}

TEST(FilterHelpersTest, UnknownExecutablePathNeverMatches) {
    ProcessInfo process = makeProcess();
    process.executablePath.clear();
    ProcessFilter filter;
    EXPECT_TRUE(Internal::passesStaticFilters(filter, process));
    filter.executablePathContains = "";
    EXPECT_FALSE(Internal::passesStaticFilters(filter, process));
    filter.executablePathContains.reset();
    filter.executablePathRegex = std::regex("^(?!/usr/)");
    EXPECT_FALSE(Internal::passesStaticFilters(filter, process));
    process.executablePath = "/opt/tool";
    EXPECT_TRUE(Internal::passesStaticFilters(filter, process));
}

TEST(FilterHelpersTest, UnknownWorkingDirectoryNeverMatches) {
    auto process = makeProcess();
    process.currentWorkingDirectory.clear();
    ProcessFilter filter;
    filter.currentWorkingDirectoryContains = "";
    EXPECT_FALSE(Internal::passesStaticFilters(filter, process));
    filter.currentWorkingDirectoryContains.reset();
    filter.currentWorkingDirectoryRegex.emplace(".*");
    EXPECT_FALSE(Internal::passesStaticFilters(filter, process));
    process.currentWorkingDirectory = "/";
    EXPECT_TRUE(Internal::passesStaticFilters(filter, process));
}

TEST(FilterHelpersTest, TextAndPatternMustBothMatch) {
    const auto process = makeProcess();
    const std::vector<NetworkConnection> connections{
        makeConn(kSshPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "10.0.0.5"),
    };
    ProcessFilter filter;
    ProcessFilter::NetworkFilterCriteria networkFilter;
    struct StringFilterCase {
        const char* field;
        std::optional<std::string>& text;
        std::optional<std::regex>& pattern;
        const char* matchingText;
        const char* otherText;
        const char* matchingPattern;
    };
    const auto cases = std::to_array<StringFilterCase>({
        {
            .field = "name", .text = filter.nameContains, .pattern = filter.nameRegex,
            .matchingText = "fire", .otherText = "Fire", .matchingPattern = "fox$",
        },
        {
            .field = "command line", .text = filter.cmdlineContains, .pattern = filter.cmdlineRegex,
            .matchingText = "firefox", .otherText = "Firefox", .matchingPattern = "remote$",
        },
        {
            .field = "executable path", .text = filter.executablePathContains, .pattern = filter.executablePathRegex,
            .matchingText = "/usr/bin", .otherText = "/USR/bin", .matchingPattern = "fox$",
        },
        {
            .field = "working directory", .text = filter.currentWorkingDirectoryContains,
            .pattern = filter.currentWorkingDirectoryRegex,
            .matchingText = "home", .otherText = "Home", .matchingPattern = "alice$",
        },
        {
            .field = "local address", .text = networkFilter.localAddressContains,
            .pattern = networkFilter.localAddressRegex,
            .matchingText = "27.0", .otherText = "10.", .matchingPattern = "[.]1$",
        },
        {
            .field = "remote address", .text = networkFilter.remoteAddressContains,
            .pattern = networkFilter.remoteAddressRegex,
            .matchingText = "10.", .otherText = "11.", .matchingPattern = "[.]5$",
        },
    });
    const auto matches = [&] {
        return Internal::passesStaticFilters(filter, process) &&
               Internal::passesNetworkFilter(networkFilter, connections);
    };

    for (const auto& [field, text, pattern, matchingText, otherText, matchingPattern] : cases) {
        SCOPED_TRACE(field);
        text = matchingText;
        pattern.emplace(matchingPattern);
        EXPECT_TRUE(matches());

        pattern.emplace("^absent$");
        EXPECT_FALSE(matches()) << "Only the text matches";

        text = otherText;
        pattern.emplace(matchingPattern);
        EXPECT_FALSE(matches()) << "Only the pattern matches";

        text.reset();
        pattern.reset();
    }
}

TEST(FilterHelpersTest, StateFilterMatchAndNonMatch) {
    ProcessFilter match;
    match.stateFilter = 'S';
    EXPECT_TRUE(Internal::passesStaticFilters(match, makeProcess()));

    ProcessFilter nonMatch;
    nonMatch.stateFilter = 'R';
    EXPECT_FALSE(Internal::passesStaticFilters(nonMatch, makeProcess()));
}

TEST(FilterHelpersTest, StateFilterEmptyStateIsNonMatch) {
    // A ProcessInfo whose state is empty must not match a state filter, and the
    // check must not call std::string::front() on an empty string (UB).
    ProcessInfo emptyState = makeProcess();
    emptyState.state.clear();

    ProcessFilter filter;
    filter.stateFilter = 'S';
    EXPECT_FALSE(Internal::passesStaticFilters(filter, emptyState));
}

TEST(FilterHelpersTest, UidFilterMatchAndNonMatch) {
    ProcessFilter match;
    match.uidFilter = static_cast<uint32_t>(kProcUid);
    EXPECT_TRUE(Internal::passesStaticFilters(match, makeProcess()));

    ProcessFilter nonMatch;
    nonMatch.uidFilter = 0U;
    EXPECT_FALSE(Internal::passesStaticFilters(nonMatch, makeProcess()));
}

TEST(FilterHelpersTest, ThreadRangeEdges) {
    // threadCount == kProcThreads: inclusive bounds pass.
    ProcessFilter within;
    within.minThreads = kProcThreads;
    within.maxThreads = kProcThreads;
    EXPECT_TRUE(Internal::passesStaticFilters(within, makeProcess()));

    ProcessFilter belowMin;
    belowMin.minThreads = kProcThreads + 1;
    EXPECT_FALSE(Internal::passesStaticFilters(belowMin, makeProcess()));

    ProcessFilter aboveMax;
    aboveMax.maxThreads = kProcThreads - 1;
    EXPECT_FALSE(Internal::passesStaticFilters(aboveMax, makeProcess()));
}

TEST(FilterHelpersTest, MemoryRangeEdges) {
    ProcessFilter filter;
    filter.minResidentMemoryKB = kProcRssKb - 1;
    filter.maxResidentMemoryKB = kProcRssKb + 1;
    filter.minVirtualMemoryKB = kProcVmKb - 1;
    filter.maxVirtualMemoryKB = kProcVmKb + 1;
    for (const auto& [field, memory] : {
             std::pair{"resident", &ProcessInfo::residentMemoryKB},
             std::pair{"virtual", &ProcessInfo::virtualMemoryKB},
         }) {
        for (const int offset : {-2, -1, 1, 2}) {
            SCOPED_TRACE(std::string(field) + " " + std::to_string(offset));
            auto process = makeProcess();
            process.*memory += offset;
            EXPECT_EQ(Internal::passesStaticFilters(filter, process), offset == -1 || offset == 1);
        }
    }
}

TEST(FilterHelpersTest, PpidFilterMatchAndNonMatch) {
    ProcessFilter match;
    match.ppidFilter = kProcPpid;
    EXPECT_TRUE(Internal::passesStaticFilters(match, makeProcess()));

    ProcessFilter nonMatch;
    nonMatch.ppidFilter = kProcPpid + 1;
    EXPECT_FALSE(Internal::passesStaticFilters(nonMatch, makeProcess()));
}

TEST(FilterHelpersTest, CustomPredicateGates) {
    ProcessFilter reject;
    reject.customPredicate = [](const ProcessInfo&) { return false; };
    EXPECT_FALSE(Internal::passesStaticFilters(reject, makeProcess()));

    ProcessFilter accept;
    accept.customPredicate = [](const ProcessInfo& p) { return p.pid == kProcPid; };
    EXPECT_TRUE(Internal::passesStaticFilters(accept, makeProcess()));
}

// --- passesNetworkFilter ---------------------------------------------------

TEST(FilterHelpersTest, NetworkFilterMatchesAnyConnection) {
    std::vector<NetworkConnection> conns{
        makeConn(kSshPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "0.0.0.0"),
        makeConn(kAltHttpPort, "ESTABLISHED", SocketType::tcp, AddressFamily::iPv4, "10.0.0.5"),
    };
    ProcessFilter::NetworkFilterCriteria crit;
    crit.localPort = kAltHttpPort;
    EXPECT_TRUE(Internal::passesNetworkFilter(crit, conns));
}

TEST(FilterHelpersTest, NetworkFilterNoMatch) {
    std::vector<NetworkConnection> conns{
        makeConn(kSshPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "0.0.0.0"),
    };
    ProcessFilter::NetworkFilterCriteria crit;
    crit.localPort = kUnusedPort;
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));
}

TEST(FilterHelpersTest, NetworkFilterMatchesSocketsWithoutAPeer) {
    auto listener = makeConn(kSshPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "*");
    auto unconnected = makeConn(kAltHttpPort, "UNCONN", SocketType::udp, AddressFamily::iPv4, "*");
    listener.remotePort = 0;
    unconnected.remotePort = 0;
    const auto connected = makeConn(kAltHttpPort, "ESTABLISHED", SocketType::tcp, AddressFamily::iPv4, "10.0.0.5");

    ProcessFilter::NetworkFilterCriteria crit;
    const auto check = [&](const char* field) {
        SCOPED_TRACE(field);
        EXPECT_TRUE(Internal::passesNetworkFilter(crit, {&listener, 1}));
        EXPECT_TRUE(Internal::passesNetworkFilter(crit, {&unconnected, 1}));
        EXPECT_FALSE(Internal::passesNetworkFilter(crit, {&connected, 1}));
    };
    crit.remotePort = 0;
    check("remote port");
    crit = {};
    crit.remoteAddressContains = "*";
    check("remote address substring");
    crit = {};
    crit.remoteAddressRegex.emplace(R"(^\*$)");
    check("remote address regex");
}

TEST(FilterHelpersTest, FiltersMatchNoMoreThanTheyName) {
    ProcessFilter filter;
    filter.userFilter = "ali"; // only a part of the name
    EXPECT_FALSE(Internal::passesStaticFilters(filter, makeProcess()));

    // The connection has each of these values in another place or as a part of a longer one.
    const std::vector connections{makeConn(kSshPort, "CLOSE_WAIT", SocketType::tcp, AddressFamily::iPv6, "::ffff:10.0.0.5")};
    using Criteria = ProcessFilter::NetworkFilterCriteria;
    const auto matches = [&connections](auto member, const auto& value) {
        Criteria criteria;
        criteria.*member = value;
        return Internal::passesNetworkFilter(criteria, connections);
    };
    EXPECT_FALSE(matches(&Criteria::localPort, kHttpsRemotePort));
    EXPECT_FALSE(matches(&Criteria::remotePort, kSshPort));
    EXPECT_FALSE(matches(&Criteria::socketType, SocketType::udp));
    EXPECT_FALSE(matches(&Criteria::addressFamily, AddressFamily::iPv4));
    EXPECT_TRUE(matches(&Criteria::state, "CLOSE_WAIT"));
    EXPECT_FALSE(matches(&Criteria::state, "CLOSE"));
    EXPECT_FALSE(matches(&Criteria::state, "close_wait"));
    EXPECT_FALSE(matches(&Criteria::remoteAddressContains, "127.0.0.1"));
    EXPECT_TRUE(matches(&Criteria::remoteAddressContains, "10.0.0")); // not only from the start
}

TEST(FilterHelpersTest, NetworkFilterMatchesSocketTypeAndAddressFamily) {
    std::vector<NetworkConnection> conns{
        makeConn(kSshPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "0.0.0.0"),
        makeConn(kAltHttpPort, "UNCONN", SocketType::udp, AddressFamily::iPv6, "*"),
    };
    // Protocol text is ignored; matching uses the typed fields only.
    conns[0].protocol = "UDP6";
    conns[1].protocol = "TCP";

    ProcessFilter::NetworkFilterCriteria crit;
    crit.socketType = SocketType::tcp;
    EXPECT_TRUE(Internal::passesNetworkFilter(crit, conns));
    crit.socketType = SocketType::unknown;
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));

    crit = {};
    crit.addressFamily = AddressFamily::iPv6;
    EXPECT_TRUE(Internal::passesNetworkFilter(crit, conns));
    crit.addressFamily = AddressFamily::unknown;
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));

    crit.socketType = SocketType::tcp;
    crit.addressFamily = AddressFamily::iPv4;
    EXPECT_TRUE(Internal::passesNetworkFilter(crit, conns));

    crit.addressFamily = AddressFamily::iPv6;
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));
}

TEST(FilterHelpersTest, NetworkFilterEmptyConnectionsFails) {
    ProcessFilter::NetworkFilterCriteria crit;
    crit.state = "LISTEN";
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, {}));
}

TEST(FilterHelpersTest, NetworkFilterRequiresAllCriteriaOnOneConnection) {
    // One connection matches the port, a different one matches the state;
    // no single connection matches both, so the filter must fail.
    std::vector<NetworkConnection> conns{
        makeConn(kAltHttpPort, "LISTEN", SocketType::tcp, AddressFamily::iPv4, "0.0.0.0"),
        makeConn(kSshPort, "ESTABLISHED", SocketType::tcp, AddressFamily::iPv4, "10.0.0.5"),
    };
    ProcessFilter::NetworkFilterCriteria crit;
    crit.localPort = kAltHttpPort;
    crit.state = "ESTABLISHED";
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));

    conns[0].localAddress = "0.0.0.0";
    crit.localPort.reset();
    crit.localAddressContains = "0.0.0";
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));
    crit.localAddressContains.reset();
    crit.localAddressRegex.emplace("^0[.]");
    EXPECT_FALSE(Internal::passesNetworkFilter(crit, conns));
    crit.state = "LISTEN";
    EXPECT_TRUE(Internal::passesNetworkFilter(crit, conns));
}
