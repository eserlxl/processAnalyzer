// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <cstdlib>
#include <ctime>
#include <latch>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

using namespace process_analyzer;

constexpr long long unixEpochSeconds = 0LL;
// Value close to the Year 2038 problem boundary for 32-bit signed time_t
constexpr long long year2038MaxSignedTimestamp = 2147483647LL;
// Value that would overflow a 32-bit signed time_t
constexpr long long year2038OverflowTimestamp = 2147483648LL;
// A specific leap year date (e.g., March 1, 2024) timestamp
constexpr long long leapYearTimestamp = 1709251200LL; // March 1, 2024 00:00:00 UTC
// A specific non-leap year date (e.g., March 1, 2023) timestamp
constexpr long long nonLeapYearTimestamp = 1677628800LL; // March 1, 2023 00:00:00 UTC
// A specific date for testing formatTimestamp with time_point
constexpr long long specificDateTimestamp = 1698391800LL; // October 27, 2023 07:30:00 UTC
// A specific date around year 1000 AD.
constexpr long long distantPastTimestamp = -30610224000LL; // 1000-01-01 00:00:00 UTC
// A very distant future date, close to the max for signed 64-bit time_t
constexpr long long distantFutureTimestamp = 9223372036854775807LL; // max signed 64-bit int
constexpr long long timestamp2037End = 2145916799LL; // 2037-12-31 23:59:59 UTC

TEST(TimeUtilsTest, FormatElapsedTime) {
    for (const auto& [seconds, expected] : std::to_array<std::pair<long long, std::string_view>>({
             {0, "0s"}, {59, "59s"}, {60, "1m 0s"}, {61, "1m 1s"}, {330, "5m 30s"},
             {3600, "1h 0m 0s"}, {3661, "1h 1m 1s"}, {7380, "2h 3m 0s"},
             {86400, "1d 0h 0m 0s"}, {86401, "1d 0h 0m 1s"}, {2628330, "30d 10h 5m 30s"},
         })) {
        SCOPED_TRACE(seconds);
        EXPECT_EQ(utils::formatElapsedTime(seconds).value_or("an error"), expected);
    }
    for (const auto seconds : {-1LL, -100LL}) {
        SCOPED_TRACE(seconds);
        EXPECT_EQ(utils::formatElapsedTime(seconds),
                  std::unexpected(utils::make_error_code(utils::UtilsError::invalidArgument)));
    }
}

TEST(TimeUtilsTest, FormatTimestampUnix) {
    // Test Unix epoch
    auto resultEpoch = utils::formatTimestamp(unixEpochSeconds);
    ASSERT_TRUE(resultEpoch.has_value());
    EXPECT_EQ(resultEpoch.value(), "1970-01-01 00:00:00");

    // Test date around the Year 2038 boundary (max 32-bit signed time_t)
    auto resultMaxSigned = utils::formatTimestamp(year2038MaxSignedTimestamp);
    ASSERT_TRUE(resultMaxSigned.has_value());
    // This value corresponds to 2038-01-19 03:14:07 UTC
    EXPECT_EQ(resultMaxSigned.value(), "2038-01-19 03:14:07");

    // Test Year 2038 overflow case (value that exceeds 32-bit signed int)
    auto resultOverflow = utils::formatTimestamp(year2038OverflowTimestamp);
    ASSERT_TRUE(resultOverflow.has_value());
    // This value corresponds to 2038-01-19 03:14:08 UTC
    EXPECT_EQ(resultOverflow.value(), "2038-01-19 03:14:08");

    // Test a leap year date (e.g., March 1, 2024)
    auto resultLeap = utils::formatTimestamp(leapYearTimestamp);
    ASSERT_TRUE(resultLeap.has_value());
    EXPECT_EQ(resultLeap.value(), "2024-03-01 00:00:00");

    // Test a non-leap year date (e.g., March 1, 2023)
    auto resultNonLeap = utils::formatTimestamp(nonLeapYearTimestamp);
    ASSERT_TRUE(resultNonLeap.has_value());
    EXPECT_EQ(resultNonLeap.value(), "2023-03-01 00:00:00");

    auto resultNegative = utils::formatTimestamp(-1LL);
    ASSERT_TRUE(resultNegative.has_value());
    EXPECT_EQ(resultNegative.value(), "1969-12-31 23:59:59");
}

TEST(TimestampRangeTest, FormatsUnixSecondsOutsideSystemClockRange) {
    constexpr long long farFutureSeconds = 20000000000LL;
    EXPECT_EQ(utils::formatTimestamp(farFutureSeconds).value_or("an error"), "2603-10-11 11:33:20");
    EXPECT_EQ(utils::formatTimestamp(distantPastTimestamp).value_or("an error"), "1000-01-01 00:00:00");
}

TEST(TimestampRangeTest, RejectsUnixSecondsOutsideCalendarRange) {
    const auto result = utils::formatTimestamp(distantFutureTimestamp);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::outOfRange));
}

TEST(TimestampRangeTest, FormatsTheEarliestTimePoint) {
    using Clock = std::chrono::system_clock;
    EXPECT_EQ(utils::formatTimestamp(Clock::time_point::min(), "%F %T").value_or("an error"), "1677-09-21 00:12:43");
    EXPECT_EQ(utils::formatTimestamp(Clock::time_point::max(), "%F %T").value_or("an error"), "2262-04-11 23:47:16");
}

TEST(TimeUtilsTest, FormatTimestampChrono) {
    // Test a date in the past (e.g., year 1970-01-01 00:00:01)
    auto pastTp = std::chrono::system_clock::from_time_t(1);
    auto formattedPastStr = utils::formatTimestamp(pastTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedPastStr.has_value());
    EXPECT_EQ(formattedPastStr.value(), "1970-01-01 00:00:01");
    EXPECT_EQ(utils::formatTimestamp(std::chrono::system_clock::time_point(std::chrono::nanoseconds(-1)), "%F %T")
                  .value_or("an error"), "1969-12-31 23:59:59");

    // Test a date in the future (e.g., year 2037-12-31 23:59:59)
    auto futureTp = std::chrono::system_clock::from_time_t(timestamp2037End);
    auto formattedFutureStr = utils::formatTimestamp(futureTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedFutureStr.has_value());
    EXPECT_EQ(formattedFutureStr.value(), "2037-12-31 23:59:59");

    // Test a specific date with various format strings
    auto specificTp = std::chrono::system_clock::from_time_t(specificDateTimestamp);

    auto formattedStr1 = utils::formatTimestamp(specificTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedStr1.has_value());
    EXPECT_EQ(formattedStr1.value(), "2023-10-27 07:30:00");

    auto formattedStr2 = utils::formatTimestamp(specificTp, "%F %T"); // %F is %Y-%m-%d, %T is %H:%M:%S
    ASSERT_TRUE(formattedStr2.has_value());
    EXPECT_EQ(formattedStr2.value(), "2023-10-27 07:30:00");

    auto formattedStr3 = utils::formatTimestamp(specificTp, "%Y/%m/%d %I:%M:%S %p"); // 12-hour clock with AM/PM
    ASSERT_TRUE(formattedStr3.has_value());
    EXPECT_EQ(formattedStr3.value(), "2023/10/27 07:30:00 AM");

    // Test error path for empty format string
    auto formattedStrEmptyFormat = utils::formatTimestamp(specificTp, "");
    EXPECT_FALSE(formattedStrEmptyFormat.has_value());
    EXPECT_EQ(formattedStrEmptyFormat.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

TEST(TimeUtilsTest, TimestampsStayUtcInAnotherTimeZone) {
    const char* zone = std::getenv("TZ");
    const auto previous = zone != nullptr ? std::optional<std::string>{zone} : std::nullopt;
    // Nine hours east of UTC. This spelling needs no zone file.
    ASSERT_EQ(::setenv("TZ", "TST-9", 1), 0);
    ::tzset();

    EXPECT_EQ(utils::formatTimestamp(unixEpochSeconds).value_or("an error"), "1970-01-01 00:00:00");
    EXPECT_EQ(utils::formatTimestamp(std::chrono::system_clock::from_time_t(specificDateTimestamp), "%F %T")
                  .value_or("an error"), "2023-10-27 07:30:00");

    if (previous) ::setenv("TZ", previous->c_str(), 1);
    else ::unsetenv("TZ");
    ::tzset();
}

// The header promises this. The buffer of gmtime() belongs to all threads.
TEST(TimeUtilsTest, ThreadsDoNotMixUpTheirDates) {
    std::latch start{2};
    const auto checkDate = [&](std::chrono::sys_days day, const std::string& date) {
        constexpr int rounds = 2000;
        start.arrive_and_wait();
        for (int i = 0; i < rounds; ++i) {
            ASSERT_EQ(utils::formatTimestamp(day, "%Y-%m-%d").value_or(""), date);
        }
    };
    const auto feb2001 = std::chrono::sys_days{std::chrono::year{2001} / std::chrono::month{2} / std::chrono::day{3}};
    const auto dec2024 = std::chrono::sys_days{std::chrono::year{2024} / std::chrono::month{12} / std::chrono::day{31}};
    const std::jthread other(checkDate, feb2001, "2001-02-03");
    checkDate(dec2024, "2024-12-31");
}
