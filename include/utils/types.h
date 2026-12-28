// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#pragma once

#include <system_error>
#include <expected>
#include <string>
#include <type_traits> // Required for std::is_signed_v, std::make_unsigned_t

namespace utils {

// Define the Result type for consistent error handling
template <typename T>
using Result = ::std::expected<T, ::std::error_code>;

enum class UtilsError { // NOLINT(performance-enum-size) -- std::error_code carries the value as an int
    none = 0,
    analyzerPermissionDenied,
    analyzerParsingError,
    analyzerProcessNotFound,
    fileNotFound,
    fileTooLarge,
    invalidArgument,
    invalidTimeFormat,
    ioError,
    notADirectory,
    outOfRange,
    permissionDenied,
    timeParseError,
    unknownError,
};

// Define the custom error category class and its methods directly in the header.
// This ensures UtilsErrorCategory is a complete type everywhere it's used.
class UtilsErrorCategory : public ::std::error_category {
    UtilsErrorCategory() = default;
    friend const UtilsErrorCategory& utilsErrorCategory();

public:
    [[nodiscard]] const char* name() const noexcept override {
        return "UtilsError";
    }

    [[nodiscard]] ::std::string message(int ev) const override {
        switch (ev) { // Switch on integer value directly
            case static_cast<int>(UtilsError::none): return "No error";
            case static_cast<int>(UtilsError::fileNotFound): return "File or directory not found";
            case static_cast<int>(UtilsError::permissionDenied): return "Permission denied";
            case static_cast<int>(UtilsError::ioError): return "I/O error";
            case static_cast<int>(UtilsError::invalidArgument): return "Invalid argument";
            case static_cast<int>(UtilsError::notADirectory): return "Not a directory";
            case static_cast<int>(UtilsError::fileTooLarge): return "File is too large to process";
            case static_cast<int>(UtilsError::invalidTimeFormat): return "Invalid time format";
            case static_cast<int>(UtilsError::timeParseError): return "Time parsing error";
            case static_cast<int>(UtilsError::outOfRange): return "Value out of range";
            case static_cast<int>(UtilsError::unknownError): return "Unknown error";
            // Analyzer specific errors
            case static_cast<int>(UtilsError::analyzerProcessNotFound): return "Analyzer: Process not found";
            case static_cast<int>(UtilsError::analyzerParsingError): return "Analyzer: Parsing error";
            case static_cast<int>(UtilsError::analyzerPermissionDenied): return "Analyzer: Permission denied";
            default: return "Unknown UtilsError";
        }
    }

    [[nodiscard]] ::std::error_condition default_error_condition(int code) const noexcept override {
        switch (static_cast<UtilsError>(code)) {
            case UtilsError::none:
                return {};
            case UtilsError::fileNotFound:
                return ::std::errc::no_such_file_or_directory;
            case UtilsError::permissionDenied:
            case UtilsError::analyzerPermissionDenied:
                return ::std::errc::permission_denied;
            case UtilsError::ioError:
                return ::std::errc::io_error;
            case UtilsError::invalidArgument:
            case UtilsError::invalidTimeFormat:
            case UtilsError::timeParseError:
            case UtilsError::analyzerParsingError:
                return ::std::errc::invalid_argument;
            case UtilsError::fileTooLarge:
                return ::std::errc::file_too_large;
            case UtilsError::outOfRange:
                return ::std::errc::result_out_of_range;
            case UtilsError::notADirectory:
                return ::std::errc::not_a_directory;
            case UtilsError::analyzerProcessNotFound:
                return ::std::errc::no_such_process;
            default:
                return ::std::error_category::default_error_condition(code);
        }
    }
};

// Define the accessor function for the custom error category inline in the header.
inline const UtilsErrorCategory& utilsErrorCategory() {
    static UtilsErrorCategory instance;
    return instance;
}

// Define make_error_code inline in the header.
inline ::std::error_code make_error_code(UtilsError e) { // NOLINT(readability-identifier-naming) -- required name for std::error_code ADL
    return {static_cast<int>(e), utilsErrorCategory()};
}

} // namespace utils

// Specializations must be in namespace std
namespace std {
template <>
struct is_error_code_enum<utils::UtilsError> : ::std::true_type {};
} // namespace std
