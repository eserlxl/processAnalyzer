// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/types.h"
#include "utils/string.h"
#include "gtest/gtest.h"
#include <array>
#include <limits>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

// --- Test Cases ---

TEST(ParseIntegerNoThrowTest, BasicFunctionality) {
    EXPECT_EQ(utils::parseInteger<int>("123", 10), 123);
    EXPECT_EQ(utils::parseInteger<int>("-456", 10), -456);
    EXPECT_EQ(utils::parseInteger<long>("-456", 10), -456L);
    EXPECT_EQ(utils::parseInteger<short>("123", 10), 123);
    EXPECT_EQ(utils::parseInteger<unsigned char>("255", 10), 255);
    EXPECT_EQ(utils::parseInteger<uint32_t>("4294967295", 10), 4294967295U);
}

TEST(ParseIntegerNoThrowTest, BaseVariations) {
    // Hex
    EXPECT_EQ(utils::parseInteger<int>("FF", 16), 255);
    EXPECT_EQ(utils::parseInteger<int>("ff", 16), 255);

    // Octal
    EXPECT_EQ(utils::parseInteger<int>("77", 8), 63);

    // Binary
    EXPECT_EQ(utils::parseInteger<int>("10110", 2), 22);
    EXPECT_EQ(utils::parseInteger<int>("0b10110", 2), std::nullopt); // 'b' is not a valid binary digit
}


TEST(ParseIntegerNoThrowTest, EdgeCases) {
    EXPECT_EQ(utils::parseInteger<int>("", 10), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("   ", 10), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("123a", 10), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("a123", 10), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("0", 10), 0);

    // Test with string_view
    const std::string largeString = "Some prefix 12345 some suffix";
    constexpr size_t prefixLength = 12;
    constexpr size_t numberLength = 5;
    std::string_view numberSv(largeString.data() + prefixLength, numberLength); // "12345"
    EXPECT_EQ(utils::parseInteger<int>(numberSv, 10), 12345);
}

TEST(ParseIntegerNoThrowTest, TypeLimits) {
    // Int
    EXPECT_EQ(utils::parseInteger<int>(std::to_string(std::numeric_limits<int>::max()), 10), std::numeric_limits<int>::max());
    EXPECT_EQ(utils::parseInteger<int>(std::to_string(std::numeric_limits<int>::min()), 10), std::numeric_limits<int>::min());

    // Unsigned Char
    EXPECT_EQ(utils::parseInteger<unsigned char>("255", 10), 255);
    EXPECT_EQ(utils::parseInteger<unsigned char>("0", 10), 0);
}

TEST(ParseIntegerNoThrowTest, OverflowAndUnderflow) {
    // Int overflow
    std::string maxIntStr = std::to_string(std::numeric_limits<int>::max());
    std::string posOverflowStr = maxIntStr + "0";
    EXPECT_EQ(utils::parseInteger<int>(posOverflowStr, 10), std::nullopt);

    // Int underflow
    std::string minIntStr = std::to_string(std::numeric_limits<int>::min());
    // Remove minus sign and append a digit to make it larger magnitude negative
    std::string negOverflowStr = minIntStr + "0";
    EXPECT_EQ(utils::parseInteger<int>(negOverflowStr, 10), std::nullopt);

    // Unsigned Char overflow
    EXPECT_EQ(utils::parseInteger<unsigned char>("256", 10), std::nullopt);
    EXPECT_EQ(utils::parseInteger<unsigned char>("-1", 10), std::nullopt);

    // uint32_t overflow
    std::string maxUint32Str = std::to_string(std::numeric_limits<uint32_t>::max());
    std::string uint32OverflowStr = maxUint32Str + "0";
    EXPECT_EQ(utils::parseInteger<uint32_t>(uint32OverflowStr, 10), std::nullopt);
}

TEST(ParseIntegerNoThrowTest, InvalidBases) {
    EXPECT_EQ(utils::parseInteger<int>("10", 0), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("100", 1), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("100", 37), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("100", -1), std::nullopt);
    EXPECT_EQ(utils::parseInteger<int>("100"), 100);
    EXPECT_EQ(utils::parseInteger<int>("100", 2), 4);
    EXPECT_EQ(utils::parseInteger<int>("100", 36), 1296);
}

TEST(UtilsErrorConditionTest, MessagesAndConditions) {
    using enum utils::UtilsError;
    using ErrorCase = std::tuple<utils::UtilsError, std::string_view, std::optional<std::error_condition>>;
    const auto cases = std::to_array<ErrorCase>({
        {none, "No error", std::error_condition{}},
        {analyzerPermissionDenied, "Analyzer: Permission denied", std::errc::permission_denied},
        {analyzerParsingError, "Analyzer: Parsing error", std::errc::invalid_argument},
        {analyzerProcessNotFound, "Analyzer: Process not found", std::errc::no_such_process},
        {analyzerSystemError, "Analyzer: System error", std::nullopt},
        {basePathNotAncestor, "Base path is not an ancestor", std::errc::invalid_argument},
        {commandExecutionError, "Command execution error", std::nullopt},
        {commandFailed, "Command failed", std::nullopt},
        {commandNotFound, "Command not found", std::errc::no_such_file_or_directory},
        {directoryNotEmpty, "Directory not empty", std::errc::directory_not_empty},
        {diskFull, "Disk full", std::errc::no_space_on_device},
        {envVarNotFound, "Environment variable not found", std::nullopt},
        {fileAlreadyExists, "File already exists", std::errc::file_exists},
        {fileNotFound, "File or directory not found", std::errc::no_such_file_or_directory},
        {fileTooLarge, "File is too large to process", std::errc::file_too_large},
        {invalidArgument, "Invalid argument", std::errc::invalid_argument},
        {invalidBase64Input, "Invalid Base64 input", std::errc::invalid_argument},
        {invalidPathFormat, "Invalid path format", std::errc::invalid_argument},
        {invalidTimeFormat, "Invalid time format", std::errc::invalid_argument},
        {invalidUrlEncoding, "Invalid URL encoding", std::errc::invalid_argument},
        {invalidUuidFormat, "Invalid UUID format", std::errc::invalid_argument},
        {ioError, "I/O error", std::errc::io_error},
        {isADirectory, "Is a directory", std::errc::is_a_directory},
        {noSpaceOnDevice, "No space left on device", std::errc::no_space_on_device},
        {notAFile, "Not a file", std::nullopt},
        {notADirectory, "Not a directory", std::errc::not_a_directory},
        {outOfRange, "Value out of range", std::errc::result_out_of_range},
        {pathError, "Path error", std::errc::invalid_argument},
        {pathNotAbsolute, "Path is not absolute", std::errc::invalid_argument},
        {pathNotRelative, "Path is not relative", std::errc::invalid_argument},
        {permissionDenied, "Permission denied", std::errc::permission_denied},
        {permissionDeniedCwd, "Permission denied for changing CWD", std::errc::permission_denied},
        {processSpawnFailure, "Process spawn failure", std::nullopt},
        {tempDirectoryError, "Temporary directory error", std::errc::operation_not_supported},
        {timeParseError, "Time parsing error", std::errc::invalid_argument},
        {traversalStopped, "Directory traversal stopped by callback", std::errc::operation_canceled},
        {unsupportedOperation, "Unsupported operation", std::errc::operation_not_supported},
        {unknownError, "Unknown error", std::nullopt},
    });

    int index = 0;
    for (const auto& [error, message, condition] : cases) {
        SCOPED_TRACE(message);
        EXPECT_EQ(std::to_underlying(error), index);
        ++index;
        const auto code = utils::make_error_code(error);
        const auto expected = condition.value_or(std::error_condition(code.value(), code.category()));
        EXPECT_STREQ(code.category().name(), "UtilsError");
        EXPECT_EQ(code.message(), message);
        EXPECT_EQ(code.default_error_condition(), expected);
        EXPECT_EQ(code, expected);
        if (!condition) {
            EXPECT_NE(code, std::errc::operation_not_permitted);
        }
    }
    // A new value needs a row above.
    EXPECT_EQ(utils::utilsErrorCategory().message(index), "Unknown UtilsError");
}
