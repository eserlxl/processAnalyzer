// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include <ctime>
#include <gtest/gtest.h>
#include <chrono>
#include <latch>
#include <string>
#include <locale>
#include <string_view>
#include <thread>
// #include <stdexcept> // Required for std::runtime_error if using custom Result

// Define constants for clarity and maintainability using camelCase for global scope, ensuring long long arithmetic
constexpr long long secondsPerMinute = 60LL;
constexpr long long secondsPerHour = 60LL * secondsPerMinute;
constexpr long long secondsPerDay = 24LL * secondsPerHour;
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


// Define constants for magic numbers used in tests
constexpr long long fiftyNineSeconds = 59LL;
constexpr long long thirtyDays = 30LL;
constexpr long long tenHours = 10LL;
constexpr long long fiveMinutes = 5LL;
constexpr long long thirtySeconds = 30LL;
constexpr long long twoHours = 2LL;
constexpr long long threeMinutes = 3LL;
constexpr long long oneSecond = 1LL;
constexpr long long negativeTestValue = -100LL;

// Test suite for time utility functions
TEST(TimeUtilsTest, CurrentTimeIsBetweenClockReadings) {
    const auto checkTime = []<typename Clock>(Clock, auto getTime) {
        const auto before = Clock::now();
        const auto result = getTime();
        const auto after = Clock::now();
        ASSERT_TRUE(result.has_value());
        EXPECT_GE(result.value(), before);
        EXPECT_LE(result.value(), after);
    };
    checkTime(std::chrono::system_clock{}, utils::getCurrentSystemTime);
    checkTime(std::chrono::steady_clock{}, utils::getCurrentSteadyTime);
}

TEST(TimeUtilsTest, FormatElapsedTime) {
    // Test zero seconds
    auto resultZero = utils::formatElapsedTime(0);
    ASSERT_TRUE(resultZero.has_value());
    EXPECT_EQ(resultZero.value(), "0s");

    // Test less than a minute
    auto resultBelowMinute = utils::formatElapsedTime(fiftyNineSeconds);
    ASSERT_TRUE(resultBelowMinute.has_value());
    EXPECT_EQ(resultBelowMinute.value(), "59s");

    // Test exactly one minute
    auto resultAtMinute = utils::formatElapsedTime(secondsPerMinute);
    ASSERT_TRUE(resultAtMinute.has_value());
    EXPECT_EQ(resultAtMinute.value(), "1m 0s");

    // Test just over one minute
    auto resultAboveMinute = utils::formatElapsedTime(secondsPerMinute + oneSecond);
    ASSERT_TRUE(resultAboveMinute.has_value());
    EXPECT_EQ(resultAboveMinute.value(), "1m 1s");

    // Test exactly one hour
    auto resultAtHour = utils::formatElapsedTime(secondsPerHour);
    ASSERT_TRUE(resultAtHour.has_value());
    EXPECT_EQ(resultAtHour.value(), "1h 0m 0s");

    // Test just over one hour (1h 1m 1s)
    auto resultAboveHour = utils::formatElapsedTime(secondsPerHour + secondsPerMinute + oneSecond);
    ASSERT_TRUE(resultAboveHour.has_value());
    EXPECT_EQ(resultAboveHour.value(), "1h 1m 1s");

    // Test exactly one day
    auto resultAtDay = utils::formatElapsedTime(secondsPerDay);
    ASSERT_TRUE(resultAtDay.has_value());
    EXPECT_EQ(resultAtDay.value(), "1d 0h 0m 0s");

    // Test just over one day (1d 0h 0m 1s)
    auto resultAboveDay = utils::formatElapsedTime(secondsPerDay + oneSecond);
    ASSERT_TRUE(resultAboveDay.has_value());
    EXPECT_EQ(resultAboveDay.value(), "1d 0h 0m 1s");

    // Test a duration resulting in only minutes and seconds
    auto resultOnlyMinutesSeconds = utils::formatElapsedTime((fiveMinutes * secondsPerMinute) + thirtySeconds);
    ASSERT_TRUE(resultOnlyMinutesSeconds.has_value());
    EXPECT_EQ(resultOnlyMinutesSeconds.value(), "5m 30s");

    // Test a duration resulting in only hours and minutes
    auto resultOnlyHoursMinutes = utils::formatElapsedTime((twoHours * secondsPerHour) + (threeMinutes * secondsPerMinute));
    ASSERT_TRUE(resultOnlyHoursMinutes.has_value());
    EXPECT_EQ(resultOnlyHoursMinutes.value(), "2h 3m 0s");

    // Test a large input value (e.g., 30 days, 10 hours, 5 minutes, 30 seconds)
    long long totalSecondsLarge = (thirtyDays * secondsPerDay) + (tenHours * secondsPerHour) + (fiveMinutes * secondsPerMinute) + thirtySeconds;
    auto resultLarge = utils::formatElapsedTime(totalSecondsLarge);
    ASSERT_TRUE(resultLarge.has_value());
    EXPECT_EQ(resultLarge.value(), "30d 10h 5m 30s");

    // Test error path for negative inputs
    auto resultNegative = utils::formatElapsedTime(negativeTestValue);
    EXPECT_FALSE(resultNegative.has_value());
    EXPECT_EQ(resultNegative.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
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
    // Note: localtime interpretation can vary by system/timezone, assuming UTC for predictable output string
    EXPECT_EQ(resultMaxSigned.value(), "2038-01-19 03:14:07");

    // Test Year 2038 overflow case (value that exceeds 32-bit signed int)
    // NOTE: The behavior of this test is platform-dependent. On systems where std::time_t is a
    // 32-bit signed integer, this value will overflow, potentially leading to incorrect results
    // or undefined behavior. On systems with a 64-bit time_t, it will be handled as expected.
    // The utility function should ideally detect or mitigate this on 32-bit platforms.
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
    EXPECT_EQ(utils::formatTimestamp(farFutureSeconds), "2603-10-11 11:33:20");
    EXPECT_EQ(utils::formatTimestamp(distantPastTimestamp), "1000-01-01 00:00:00");
}

TEST(TimestampRangeTest, RejectsUnixSecondsOutsideCalendarRange) {
    const auto result = utils::formatTimestamp(distantFutureTimestamp);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::outOfRange));
}

TEST(TimestampRangeTest, RejectsDatesOutsideSystemClockRange) {
    const std::string format = "%Y-%m-%d %H:%M:%S";
    for (const auto* date : {"2500-01-01 00:00:00", "1600-01-01 00:00:00"}) {
        const auto result = utils::parseTimestamp(date, format);
        ASSERT_FALSE(result.has_value()) << date;
        EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::outOfRange)) << date;
    }
}

TEST(TimestampRangeTest, ParsesUnpaddedFields) {
    const std::string format = "%Y-%m-%d %H:%M:%S";
    const auto padded = utils::parseTimestamp("2024-03-09 07:30:00", format);
    ASSERT_TRUE(padded.has_value());
    EXPECT_EQ(utils::parseTimestamp("2024-3-9 07:30:00", format), padded);
    EXPECT_EQ(utils::parseTimestamp("2024-3-9 7:30:00", format), padded);

    const auto clockOnly = utils::parseTimestamp("07:30:00", "%H:%M:%S");
    ASSERT_TRUE(clockOnly.has_value());
    EXPECT_EQ(utils::parseTimestamp("7:30:00", "%H:%M:%S"), clockOnly);
}

TEST(TimestampRangeTest, RejectsWeekNumbersAndDayHalvesThatDoNotFit) {
    const auto monday = utils::parseTimestamp("2024-10-14", "%Y-%m-%d");
    ASSERT_TRUE(monday.has_value());
    EXPECT_EQ(utils::parseTimestamp("2024-W42-1", "%Y-W%W-%w"), monday);
    EXPECT_EQ(utils::parseTimestamp("2024-10-14 W42", "%Y-%m-%d W%W"), monday);
    EXPECT_EQ(utils::parseTimestamp("2024-W41-1", "%Y-W%U-%w"), monday);
    EXPECT_EQ(utils::parseTimestamp("Monday October 14 2024 W42", "%a %b %d %Y W%W"), monday);
    for (const auto* week : {"w2", "W02"}) {
        EXPECT_EQ(utils::parseTimestamp(std::string("2024-1-8 ") + week, "%Y-%m-%d W%W"), utils::parseTimestamp("2024-01-08", "%Y-%m-%d"));
    }
    const auto afternoon = utils::parseTimestamp("13:05", "%H:%M");
    ASSERT_TRUE(afternoon.has_value());
    EXPECT_EQ(utils::parseTimestamp("1:05 PM", "%I:%M %p"), afternoon);
    EXPECT_EQ(utils::parseTimestamp("13:05 pm", "%H:%M %p"), afternoon);

    const auto wrong = std::unexpected(utils::make_error_code(utils::UtilsError::invalidTimeFormat));
    // Without a weekday, this would be the first of January.
    EXPECT_EQ(utils::parseTimestamp("2024-W42", "%Y-W%W"), wrong);
    EXPECT_EQ(utils::parseTimestamp("2024-W42", "%Y-W%U"), wrong);
    EXPECT_EQ(utils::parseTimestamp("2024-10-14 W04", "%Y-%m-%d W%W"), wrong);
    EXPECT_EQ(utils::parseTimestamp("2024-03-04 01 17:30", "%Y-%m-%d %W %H:%M"), wrong);
    EXPECT_EQ(utils::parseTimestamp("1:05PM", "%H:%M%p"), wrong);
}

TEST(TimestampRangeTest, ChecksWeekNumbersAfterLocalizedDayHalves) {
    struct ReadDayHalf : std::time_get<char> {
        explicit ReadDayHalf(std::string_view name) : name(name) {}
        std::string_view name;
        iter_type do_get(iter_type first, iter_type last, std::ios_base& stream, std::ios_base::iostate& error,
                         std::tm* date, char field, char modifier) const override {
            if (field == 'p') return get(first, last, stream, error, date, name.begin(), name.end());
            return time_get::do_get(first, last, stream, error, date, field, modifier);
        }
    };
    struct WriteDayHalf : std::time_put<char> {
        explicit WriteDayHalf(std::string_view name) : name(name) {}
        std::string_view name;
        iter_type do_put(iter_type out, std::ios_base& stream, char fill, const std::tm* date,
                         char field, char modifier) const override {
            if (field == 'p') return put(out, stream, fill, date, name.begin(), name.end());
            return time_put::do_put(out, stream, fill, date, field, modifier);
        }
    };
    struct RestoreLocale {
        std::locale previous;
        ~RestoreLocale() { std::locale::global(previous); }
    };

    const auto monday = utils::parseTimestamp("2024-01-08 13:05", "%Y-%m-%d %H:%M");
    ASSERT_TRUE(monday.has_value());
    const auto wrong = std::unexpected(utils::make_error_code(utils::UtilsError::invalidTimeFormat));
    for (const std::string name : {"", "0PM"}) {
        const std::locale input(std::locale::classic(), new ReadDayHalf(name));
        const RestoreLocale restore{std::locale::global(std::locale(input, new WriteDayHalf(name)))};
        EXPECT_EQ(utils::parseTimestamp("2024-10-14 13:05 " + name + "04", "%Y-%m-%d %H:%M %p%W"), wrong) << name;
        EXPECT_EQ(utils::parseTimestamp("2024-01-08 13:05 " + name + " W2", "%Y-%m-%d %H:%M %p W%W"), monday) << name;
    }
}

TEST(TimestampRangeTest, FormatWithoutDayMeansFirstOfMonth) {
    const auto firstOfMarch = utils::parseTimestamp("2024-03-01", "%Y-%m-%d");
    ASSERT_TRUE(firstOfMarch.has_value());
    EXPECT_EQ(utils::parseTimestamp("2024-3", "%Y-%m"), firstOfMarch);
}

TEST(TimestampRangeTest, RejectsIncompleteAndTrailingInput) {
    const std::string format = "%Y-%m-%d %H:%M:%S";
    EXPECT_FALSE(utils::parseTimestamp("2024-03-09 07:30", format).has_value());
    EXPECT_FALSE(utils::parseTimestamp("2024-03-09 07:30:00 extra", format).has_value());
}

TEST(TimestampRangeTest, ParsesOnlyUtcZoneNames) {
    const std::string timestamp = "2024-01-01 12:00:00";
    const std::string format = "%Y-%m-%d %H:%M:%S";
    const auto unzoned = utils::parseTimestamp(timestamp, format);
    ASSERT_TRUE(unzoned.has_value());

    for (const auto* zone : {"UTC", "GMT"}) {
        EXPECT_EQ(utils::parseTimestamp(timestamp + " " + zone, format + " %Z"), unzoned) << zone;
    }
    for (const auto* zone : {"EST", "EET", "XYZ"}) {
        EXPECT_FALSE(utils::parseTimestamp(timestamp + " " + zone, format + " %Z").has_value()) << zone;
    }
    EXPECT_EQ(utils::parseTimestamp(timestamp + " %Z", format + " %%Z"), unzoned);
}

TEST(TimestampRangeTest, FormatsTheEarliestTimePoint) {
    using Clock = std::chrono::system_clock;
    EXPECT_EQ(utils::formatTimestamp(Clock::time_point::min(), "%F %T"), "1677-09-21 00:12:43");
    EXPECT_EQ(utils::formatTimestamp(Clock::time_point::max(), "%F %T"), "2262-04-11 23:47:16");
}

TEST(TimeUtilsTest, FormatTimestampChrono) {
    // Test a date in the past (e.g., year 1970-01-01 00:00:01)
    auto pastTp = std::chrono::system_clock::from_time_t(1);
    auto formattedPastStr = utils::formatTimestamp(pastTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedPastStr.has_value());
    EXPECT_EQ(formattedPastStr.value(), "1970-01-01 00:00:01");
    EXPECT_EQ(utils::formatTimestamp(std::chrono::system_clock::time_point(std::chrono::nanoseconds(-1)), "%F %T"),
              "1969-12-31 23:59:59");

    // Test a date in the future (e.g., year 2037-12-31 23:59:59)
    auto futureTp = std::chrono::system_clock::from_time_t(timestamp2037End);
    auto formattedFutureStr = utils::formatTimestamp(futureTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedFutureStr.has_value());
    EXPECT_EQ(formattedFutureStr.value(), "2037-12-31 23:59:59");

    // Test a specific date with various format strings
    auto specificTp = std::chrono::system_clock::from_time_t(specificDateTimestamp);

    auto formattedStr1 = utils::formatTimestamp(specificTp, "%Y-%m-%d %H:%M:%S");
    ASSERT_TRUE(formattedStr1.has_value());
    EXPECT_EQ(formattedStr1.value(), "2023-10-27 07:30:00"); // Assuming UTC for predictable output

    auto formattedStr2 = utils::formatTimestamp(specificTp, "%F %T"); // %F is %Y-%m-%d, %T is %H:%M:%S
    ASSERT_TRUE(formattedStr2.has_value());
    EXPECT_EQ(formattedStr2.value(), "2023-10-27 07:30:00");

    auto formattedStr3 = utils::formatTimestamp(specificTp, "%Y/%m/%d %I:%M:%S %p"); // 12-hour clock with AM/PM
    ASSERT_TRUE(formattedStr3.has_value());
    EXPECT_EQ(formattedStr3.value(), "2023/10/27 07:30:00 AM");

    // auto formattedStr4 = utils::formatTimestamp(specificTp, "%c"); // Locale's appropriate date and time representation
    // ASSERT_TRUE(formattedStr4.has_value());
    // // Example output for %c (locale-dependent, assuming typical US locale for predictability)
    // // On a system with UTC/GMT, it might be: Fri Oct 27 07:30:00 2023
    // // We will test against a predictable known output, assuming UTC in the test environment for consistency.
    // // Disabled due to locale dependency making it brittle in different environments.
    // // EXPECT_EQ(formattedStr4.value(), "Fri Oct 27 07:30:00 2023");

    // Test error path for empty format string
    auto formattedStrEmptyFormat = utils::formatTimestamp(specificTp, "");
    EXPECT_FALSE(formattedStrEmptyFormat.has_value());
    EXPECT_EQ(formattedStrEmptyFormat.error(), utils::make_error_code(utils::UtilsError::invalidArgument));
}

// The header promises this. The buffer of gmtime() belongs to all threads.
TEST(TimeUtilsTest, ThreadsDoNotMixUpTheirDates) {
    std::latch start{2};
    const auto roundTrips = [&](const std::string& date) {
        constexpr int rounds = 2000;
        start.arrive_and_wait();
        for (int i = 0; i < rounds; ++i) {
            const auto time = utils::parseTimestamp(date, "%Y-%m-%d");
            ASSERT_TRUE(time.has_value());
            ASSERT_EQ(utils::formatTimestamp(*time, "%Y-%m-%d").value_or(""), date);
        }
    };
    const std::jthread other(roundTrips, "2001-02-03");
    roundTrips("2024-12-31");
}

TEST(TimeUtilsTest, ParseTimestamp) {
    const std::string formatStr = "%Y-%m-%d %H:%M:%S";

    // Test valid timestamp strings with matching formats
    auto resultValid = utils::parseTimestamp("2023-10-27 07:30:00", formatStr);
    ASSERT_TRUE(resultValid.has_value());
    auto tpValid = resultValid.value();
    std::time_t ttValid = std::chrono::system_clock::to_time_t(tpValid);
    EXPECT_EQ(ttValid, specificDateTimestamp);

    // Test epoch parsing
    auto resultEpochParse = utils::parseTimestamp("1970-01-01 00:00:00", formatStr);
    ASSERT_TRUE(resultEpochParse.has_value());
    EXPECT_EQ(std::chrono::system_clock::to_time_t(resultEpochParse.value()), unixEpochSeconds);

    // Test the pre-epoch boundary: 1969-12-31 23:59:59 UTC is exactly one second
    // before the epoch, for which timegm returns -1. That -1 is a valid time, not a
    // failure sentinel, so the parse must succeed.
    auto resultPreEpoch = utils::parseTimestamp("1969-12-31 23:59:59", formatStr);
    ASSERT_TRUE(resultPreEpoch.has_value());
    EXPECT_EQ(std::chrono::system_clock::to_time_t(resultPreEpoch.value()),
              static_cast<std::time_t>(-1));

    // Test with different format string
    auto resultAltFormat = utils::parseTimestamp("2024/03/01 10:30:00", "%Y/%m/%d %H:%M:%S");
    ASSERT_TRUE(resultAltFormat.has_value());
    auto tpAlt = resultAltFormat.value();
    // This timestamp corresponds to 2024-03-01 10:30:00 UTC
    EXPECT_EQ(std::chrono::system_clock::to_time_t(tpAlt), 1709289000LL);

    // Test invalid timestamp strings (format mismatch)
    auto resultMismatch = utils::parseTimestamp("2023/10/27 07:30:00", formatStr); // Mismatched separator '/' vs '-'
    EXPECT_FALSE(resultMismatch.has_value());
    EXPECT_EQ(resultMismatch.error(), utils::make_error_code(utils::UtilsError::timeParseError));

    // Test rejection of mktime-normalized invalid dates (e.g., Feb 30th)
    auto resultInvalidDate = utils::parseTimestamp("2023-02-30 12:00:00", formatStr); // Feb 30th does not exist
    EXPECT_FALSE(resultInvalidDate.has_value());
    EXPECT_EQ(resultInvalidDate.error(), utils::make_error_code(utils::UtilsError::invalidTimeFormat));

    // Test error handling for empty timestamp string
    auto resultEmptyTimestamp = utils::parseTimestamp("", formatStr);
    EXPECT_FALSE(resultEmptyTimestamp.has_value());
    EXPECT_EQ(resultEmptyTimestamp.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    // Test error handling for empty format string
    auto resultEmptyFormat = utils::parseTimestamp("2023-10-27 07:30:00", "");
    EXPECT_FALSE(resultEmptyFormat.has_value());
    EXPECT_EQ(resultEmptyFormat.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    // Test round-trip consistency for local time interpretation
    // Parse a string and then format it back to ensure it matches the original.
    // This test implicitly checks local time interpretation if mktime/localtime are used consistently.
    auto timeTForSpecificDate = std::chrono::system_clock::from_time_t(specificDateTimestamp);
    auto formattedUtcStrResult = utils::formatTimestamp(timeTForSpecificDate, formatStr);
    ASSERT_TRUE(formattedUtcStrResult.has_value());
    const std::string& formattedUtcStr = formattedUtcStrResult.value(); // Use const& to avoid unnecessary copy

    auto parsedTpRoundtrip = utils::parseTimestamp(formattedUtcStr, formatStr);
    ASSERT_TRUE(parsedTpRoundtrip.has_value());
    auto parsedTtRoundtrip = std::chrono::system_clock::to_time_t(parsedTpRoundtrip.value());

    EXPECT_EQ(parsedTtRoundtrip, specificDateTimestamp);

    // Test specifically for the epoch time_point round trip
    auto epochTpForTest = std::chrono::system_clock::from_time_t(unixEpochSeconds);
    auto formattedEpochStrResult = utils::formatTimestamp(epochTpForTest, formatStr);
    ASSERT_TRUE(formattedEpochStrResult.has_value());
    auto parsedEpochTp = utils::parseTimestamp(formattedEpochStrResult.value(), formatStr);
    ASSERT_TRUE(parsedEpochTp.has_value());
    EXPECT_EQ(std::chrono::system_clock::to_time_t(parsedEpochTp.value()), unixEpochSeconds);

    // Note on partial date/time information:
    // The current `parseTimestamp` function expects a timestamp string that fully matches the provided `format_str`.
    // Testing partial date/time information (e.g., parsing only a date part) would require either:
    // 1. A `format_str` that only specifies the desired components (e.g., "%Y-%m-%d").
    // 2. A separate utility function designed for parsing partial timestamps.
    // The existing tests focus on full string parsing with a given format.
}
