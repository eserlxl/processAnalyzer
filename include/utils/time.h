// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#ifndef UTILS_TIME_H
#define UTILS_TIME_H

#include "utils/types.h"
#include <string>
#include <chrono>

namespace utils {

    // Time Utilities
    /// @brief Formats a time_point as UTC text according to a specified format.
    ///
    /// This function takes a `std::chrono::system_clock::time_point` and a format string
    /// to produce a human-readable date and time representation. It is thread-safe.
    ///
    /// @param tp The time_point to format.
    /// @param formatStr The format string for `std::put_time` (e.g., "%Y-%m-%d %H:%M:%S").
    /// @return The formatted string, or an error if the format is empty, produces no text, or formatting fails.
    Result<std::string> formatTimestamp(std::chrono::system_clock::time_point tp, const std::string& formatStr);
    /// @brief Formats a Unix timestamp as UTC text in "%Y-%m-%d %H:%M:%S" format.
    ///
    /// @param unixTimestamp The Unix timestamp in seconds since epoch, negative before the epoch.
    /// @return A Result object containing the formatted string on success, or an error.
    Result<std::string> formatTimestamp(long long unixTimestamp);
    /// @brief Parses UTC text into a time_point according to a specified format.
    ///
    /// Converts a string representation of a timestamp into a `std::chrono::system_clock::time_point`.
    /// This function is thread-safe and robust against malformed input strings.
    ///
    /// @param timestampStr The string to parse (e.g., "2023-10-27 10:30:00").
    /// @param formatStr The format string for `std::get_time` (e.g., "%Y-%m-%d %H:%M:%S"). `%Z` accepts only `UTC` and `GMT`.
    /// @return The parsed time_point, or an error for invalid input or a date outside the clock's range.
    Result<std::chrono::system_clock::time_point> parseTimestamp(const std::string& timestampStr, const std::string& formatStr);
    /// @brief Formats a duration in seconds into a human-readable string (e.g., "1d 2h 3m 4s").
    ///
    /// @param seconds The total number of seconds to format.
    /// @return The formatted string, or `UtilsError::invalidArgument` for a negative number.
    Result<std::string> formatElapsedTime(long long seconds);

} // namespace utils

#endif // UTILS_TIME_H
