// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/time.h"
#include <cerrno>
#include <ctime>

#include <iomanip>
#include <sstream>
#include <chrono> // Ensure chrono is included for time_point
#include <tuple>
#include <utility>

namespace utils {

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



/// @brief Gets the current time from the system clock.
/// @return A time_point from system_clock, or an error code.
Result<::std::chrono::system_clock::time_point> getCurrentSystemTime() {
    return ::std::chrono::system_clock::now();
}

/// @brief Gets the current time from the steady clock.
/// @return A time_point from steady_clock, or an error code.
Result<::std::chrono::steady_clock::time_point> getCurrentSteadyTime() {
    return ::std::chrono::steady_clock::now();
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
    bool success = false;

    // Use thread-safe C runtime functions for time conversion
#ifdef _WIN32
    if (::gmtime_s(&tmBuf, &tt) == 0) {
        success = true;
    }
#elif defined(__unix__) || defined(__unix) || defined(__linux__) || defined(__APPLE__)
    // Use standard POSIX gmtime_r.
    if (gmtime_r(&tt, &tmBuf) != nullptr) {
        success = true;
    }
#else
    if (::std::tm* tmp = ::std::gmtime(&tt)) {
        tmBuf = *tmp;
        success = true;
    }
#endif

    if (!success) {
        return ::std::unexpected(make_error_code(UtilsError::outOfRange));
    }

    ::std::stringstream ss;
    // Use std::put_time for formatting
    ss << ::std::put_time(&tmBuf, formatStr.c_str());
    if (ss.fail() || ss.str().empty()) {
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

// Reads the text again with the week number, AM or PM of the date in place of %U, %W and %p.
static bool hasWeekAndDayHalf(const ::std::string& text, ::std::string format, const ::std::tm& date, bool padded) {
    for (auto pos = format.find('%'); pos != ::std::string::npos; pos = format.find('%', pos)) {
        const auto field = format.substr(pos, 2);
        if (field != "%U" && field != "%W" && field != "%p") {
            pos += 2;
            continue;
        }
        ::std::ostringstream expected;
        expected << ::std::put_time(&date, field.c_str());
        auto replacement = expected.str();
        // In a format, a blank also matches no text.
        if (!padded && field != "%p" && replacement.starts_with('0')) replacement[0] = ' ';
        format.replace(pos, 2, replacement);
        pos += replacement.size();
    }
    ::std::istringstream stream(text);
    ::std::tm ignored{};
    stream >> ::std::get_time(&ignored, format.c_str());
    return !stream.fail();
}

Result<::std::chrono::system_clock::time_point> parseTimestamp(const ::std::string& timestampStr, const ::std::string& formatStr) {
    if (timestampStr.empty() || formatStr.empty()) {
        return ::std::unexpected(make_error_code(UtilsError::invalidArgument));
    }

    ::std::tm parsed{};
    parsed.tm_mday = 1; // A format without a day means the first of the month.
    parsed.tm_wday = -1;
    parsed.tm_yday = -1;
    // A final literal catches input that ends before get_time reads the whole format.
    constexpr char endMarker = '\x01';
    auto completeFormat = formatStr + endMarker;
    // get_time ignores the zone that it reads for %Z, so only the names of UTC may stand there.
    for (auto pos = completeFormat.find('%'); pos != ::std::string::npos; pos = completeFormat.find('%', pos + 2)) {
        if (completeFormat[pos + 1] == 'Z') {
            completeFormat.replace(pos, 2, timestampStr.contains("UTC") ? "UTC" : "GMT");
        }
    }
    ::std::istringstream ss(timestampStr + endMarker);
    ss >> ::std::get_time(&parsed, completeFormat.c_str());
    if (ss.fail()) {
        return ::std::unexpected(make_error_code(UtilsError::timeParseError));
    }
    if (ss.peek() != ::std::char_traits<char>::eof()) {
        return ::std::unexpected(make_error_code(UtilsError::invalidTimeFormat));
    }

    auto normalized = parsed;
    errno = 0;
#ifdef _WIN32
    const auto tt = _mkgmtime(&normalized);
#else
    const auto tt = timegm(&normalized);
#endif
    // The second before the epoch also converts to -1.
    if (tt == static_cast<::std::time_t>(-1) && errno != 0) {
        return ::std::unexpected(make_error_code(UtilsError::outOfRange));
    }

    if (::std::tie(parsed.tm_year, parsed.tm_mon, parsed.tm_mday, parsed.tm_hour, parsed.tm_min, parsed.tm_sec) !=
        ::std::tie(normalized.tm_year, normalized.tm_mon, normalized.tm_mday, normalized.tm_hour, normalized.tm_min, normalized.tm_sec) ||
        (parsed.tm_wday != -1 && parsed.tm_wday != normalized.tm_wday) ||
        (parsed.tm_yday != -1 && parsed.tm_yday != normalized.tm_yday)) {
        return ::std::unexpected(make_error_code(UtilsError::invalidTimeFormat));
    }
    // get_time ignores a week number without a weekday, and AM or PM after %H.
    if ((formatStr.contains("%U") || formatStr.contains("%W") || (formatStr.contains("%p") && !formatStr.contains("%I"))) &&
        !hasWeekAndDayHalf(ss.str(), completeFormat, normalized, true) &&
        !hasWeekAndDayHalf(ss.str(), completeFormat, normalized, false)) {
        return ::std::unexpected(make_error_code(UtilsError::invalidTimeFormat));
    }

    using Clock = ::std::chrono::system_clock;
    using ::std::chrono::seconds;
    constexpr auto minSeconds = ::std::chrono::ceil<seconds>(Clock::duration::min()).count();
    constexpr auto maxSeconds = ::std::chrono::floor<seconds>(Clock::duration::max()).count();
    if (tt < minSeconds || tt > maxSeconds) {
        return ::std::unexpected(make_error_code(UtilsError::outOfRange));
    }
    return Clock::from_time_t(tt);
}

} // namespace utils
