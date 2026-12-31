// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include <ctime>

#include <iomanip>
#include <sstream>
#include <chrono> // Ensure chrono is included for time_point
#include <utility>

namespace process_analyzer::utils {

// Define constants for clarity and maintainability, ensuring long long arithmetic
constexpr long long secondsPerMinute = 60LL;
constexpr long long secondsPerHour = 60LL * secondsPerMinute;
constexpr long long secondsPerDay = 24LL * secondsPerHour;

/// @brief Formats a duration in seconds into a human-readable string (e.g., "1d 2h 3m 4s").
///
/// @param seconds The total number of seconds.
/// @return A string representing the formatted duration, or an error code if the input is negative.
Result<::std::string> formatElapsedTime(long long seconds) {
    if (seconds < 0) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    long long days = seconds / secondsPerDay;
    seconds %= secondsPerDay;
    long long hours = seconds / secondsPerHour;
    seconds %= secondsPerHour;
    long long minutes = seconds / secondsPerMinute;
    seconds %= secondsPerMinute;

    ::std::string result;
    if (days > 0) {
        result += ::std::to_string(days) + "d ";
    }
    if (hours > 0 || days > 0) { // Show hours if non-zero or if days are present
        result += ::std::to_string(hours) + "h ";
    }
    if (minutes > 0 || hours > 0 || days > 0) { // Show minutes if non-zero or if hours/days are present
        result += ::std::to_string(minutes) + "m ";
    }
    result += ::std::to_string(seconds) + "s"; // Always show seconds
    return result;
}

static Result<::std::string> formatUtcTimestamp(long long unixTimestamp, const ::std::string& formatStr) {
    if (formatStr.empty()) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }
    if (!::std::in_range<::std::time_t>(unixTimestamp)) { // Possible where time_t has 32 bits.
        return ::std::unexpected(make_error_code(UtilsError::outOfRange));
    }
    const auto tt = static_cast<::std::time_t>(unixTimestamp);
    ::std::tm tmBuf{};
    if (::gmtime_r(&tt, &tmBuf) == nullptr) {
        return ::std::unexpected(make_error_code(UtilsError::outOfRange));
    }

    ::std::stringstream ss;
    ss.exceptions(::std::ios_base::badbit); // Lets std::bad_alloc through.
    // Use std::put_time for formatting
    ss << ::std::put_time(&tmBuf, formatStr.c_str());
    if (ss.fail() || ss.view().empty()) {
         return ::std::unexpected(make_error_code(UtilsError::unknownError));
    }
    return ss.str();
}

Result<::std::string> formatTimestamp(::std::chrono::system_clock::time_point tp, const ::std::string& formatStr) {
    return formatUtcTimestamp(::std::chrono::floor<::std::chrono::seconds>(tp).time_since_epoch().count(), formatStr);
}

Result<::std::string> formatTimestamp(long long unixTimestamp) {
    return formatUtcTimestamp(unixTimestamp, "%Y-%m-%d %H:%M:%S");
}

} // namespace process_analyzer::utils
