// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "utils/types.h"
#include "utils/string.h"
#include "gtest/gtest.h"
#include <limits>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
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

TEST(UtilsErrorConditionTest, StandardConditions) {
    const auto missing = utils::make_error_code(utils::UtilsError::fileNotFound);
    EXPECT_STREQ(missing.category().name(), "UtilsError");
    EXPECT_EQ(missing.message(), "File or directory not found");
    EXPECT_EQ(missing.default_error_condition(), std::errc::no_such_file_or_directory);
    EXPECT_EQ(missing, std::errc::no_such_file_or_directory);

    const auto denied = utils::make_error_code(utils::UtilsError::permissionDenied);
    EXPECT_EQ(denied.default_error_condition(), std::errc::permission_denied);
    EXPECT_EQ(denied, std::errc::permission_denied);

    const auto range = utils::make_error_code(utils::UtilsError::outOfRange);
    EXPECT_EQ(range.default_error_condition(), std::errc::result_out_of_range);
    EXPECT_EQ(range, std::errc::result_out_of_range);

    for (const auto& [error, condition] : {
             std::pair{utils::UtilsError::diskFull, std::errc::no_space_on_device},
             std::pair{utils::UtilsError::noSpaceOnDevice, std::errc::no_space_on_device},
             std::pair{utils::UtilsError::fileTooLarge, std::errc::file_too_large},
             std::pair{utils::UtilsError::traversalStopped, std::errc::operation_canceled},
             std::pair{utils::UtilsError::commandNotFound, std::errc::no_such_file_or_directory},
         }) {
        const auto code = utils::make_error_code(error);
        EXPECT_EQ(code.default_error_condition(), condition);
        EXPECT_EQ(code, condition);
    }
}

TEST(UtilsErrorConditionTest, NoneIsSuccess) {
    const auto success = utils::make_error_code(utils::UtilsError::none);
    EXPECT_EQ(success.default_error_condition(), std::error_condition{});
    EXPECT_EQ(success, std::error_condition{});
}

TEST(UtilsErrorConditionTest, UnmappedErrorsUseUtilsCategory) {
    const auto unknown = utils::make_error_code(utils::UtilsError::unknownError);
    const std::error_condition condition(unknown.value(), unknown.category());
    EXPECT_EQ(unknown.default_error_condition(), condition);
    EXPECT_EQ(unknown, condition);
}

TEST(UtilsErrorConditionTest, UnspecifiedFailuresDoNotImplyPermissionErrors) {
    for (const auto error : {
             utils::UtilsError::analyzerSystemError, utils::UtilsError::commandExecutionError,
             utils::UtilsError::commandFailed, utils::UtilsError::processSpawnFailure,
         }) {
        const auto code = utils::make_error_code(error);
        EXPECT_NE(code, std::errc::operation_not_permitted);
        EXPECT_EQ(code.default_error_condition(), std::error_condition(code.value(), code.category()));
    }
}
