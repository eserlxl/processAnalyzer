// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/string.h"
#include "utils/types.h" // For Result<T> and UtilsError
#include <clocale>
#include <string>
#include <limits>

using namespace process_analyzer;

namespace { // Anonymous namespace to avoid name collisions for helper functions and tests

// Helper to check if Result contains a specific error
template<typename T>
bool hasError(const utils::Result<T>& res, utils::UtilsError expectedError) {
    return !res.has_value() && res.error() == utils::make_error_code(expectedError);
}

// Programs can get the math functions through utils/string.h, so this file does not include <cmath>.
TEST(StringHeaderTest, BringsTheMathFunctions) {
    EXPECT_EQ(std::round(0.6), 1.0);
}

TEST(NumericSignTest, RejectsLoneAndMultipleSigns) {
    for (const auto* text : {"+", "-", "+-1", "++1"}) {
        SCOPED_TRACE(text);
        EXPECT_TRUE(hasError(utils::toLong(text), utils::UtilsError::invalidArgument));
        EXPECT_TRUE(hasError(utils::toDouble(text), utils::UtilsError::invalidArgument));
    }
}

TEST(NumericSignTest, AcceptsSingleLeadingPlus) {
    EXPECT_EQ(utils::toLong("+FF", 16), 255L);
    EXPECT_EQ(utils::toDouble("+.5"), 0.5);
    EXPECT_EQ(utils::toDouble("+1e-5"), 1e-5);
}

TEST(StringConversionTest, TrailingTextIsInvalidRegardlessOfRange) {
    for (const auto* text : {"9223372036854775808MB", "-9223372036854775809MB", "1e1000xyz", "1e-1000xyz"}) {
        SCOPED_TRACE(text);
        EXPECT_TRUE(hasError(utils::toLong(text), utils::UtilsError::invalidArgument));
        EXPECT_TRUE(hasError(utils::toDouble(text), utils::UtilsError::invalidArgument));
    }
}

// --- toLong ---
TEST(StringConversionTest, ToLongValid) {
    EXPECT_EQ(utils::toLong("123").value(), 123L);
    EXPECT_EQ(utils::toLong("-456").value(), -456L);
    EXPECT_EQ(utils::toLong("0").value(), 0L);
    EXPECT_EQ(utils::toLong("+789").value(), 789L);
    EXPECT_EQ(utils::toLong(" \t\n1000\r\f\v ").value(), 1000L); // With whitespace
    EXPECT_EQ(utils::toLong("FF", 16).value(), 255L);
    EXPECT_EQ(utils::toLong("101", 2).value(), 5L); // Binary
    EXPECT_EQ(utils::toLong("10", 8).value(), 8L); // Octal
    EXPECT_EQ(utils::toLong("Z", 36).value(), 35L);
    for (const auto limit : {std::numeric_limits<long>::min(), std::numeric_limits<long>::max()}) {
        EXPECT_EQ(utils::toLong(std::to_string(limit)), limit);
    }
}

TEST(StringConversionTest, ToLongInvalid) {
    EXPECT_TRUE(hasError(utils::toLong("123.45"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("abc"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong(""), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("   "), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("12a"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("123a"), utils::UtilsError::invalidArgument)); // Partial parse
    
    // Invalid characters for base
    EXPECT_TRUE(hasError(utils::toLong("G", 16), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("2", 2), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toLong("8", 8), utils::UtilsError::invalidArgument));

    // Prefixes not supported by std::from_chars (except sign)
    EXPECT_TRUE(hasError(utils::toLong("0xFF", 16), utils::UtilsError::invalidArgument));

    // Out-of-range base: std::from_chars requires base in [2,36]; anything else
    // (0, 1, 37, negative) must be rejected rather than invoking undefined behavior.
    for (const int base : {-1, 0, 1, 37}) {
        SCOPED_TRACE(base);
        EXPECT_TRUE(hasError(utils::toLong("10", base), utils::UtilsError::invalidArgument));
    }
}

TEST(StringConversionTest, ToLongOutOfRange) {
    // Max long + 1 (assuming 64-bit long for typical strict testing, or just a very large number)
    // "9223372036854775808" is 2^63, which is > LLONG_MAX (2^63 - 1)
    std::string overflowStr = "9223372036854775808"; 
    EXPECT_TRUE(hasError(utils::toLong(overflowStr), utils::UtilsError::outOfRange));

    // Min long - 1
    // "-9223372036854775809" is < LLONG_MIN (-2^63)
    std::string underflowStr = "-9223372036854775809";
    EXPECT_TRUE(hasError(utils::toLong(underflowStr), utils::UtilsError::outOfRange));
}

// --- toDouble ---
TEST(StringConversionTest, ToDoubleValid) {
    EXPECT_DOUBLE_EQ(utils::toDouble("123.45").value(), 123.45);
    EXPECT_DOUBLE_EQ(utils::toDouble("-123.45").value(), -123.45);
    EXPECT_DOUBLE_EQ(utils::toDouble("0.0").value(), 0.0);
    EXPECT_DOUBLE_EQ(utils::toDouble("123").value(), 123.0);
    EXPECT_DOUBLE_EQ(utils::toDouble(".5").value(), 0.5);
    EXPECT_DOUBLE_EQ(utils::toDouble("5.").value(), 5.0);
    EXPECT_DOUBLE_EQ(utils::toDouble("1e5").value(), 100000.0);
    EXPECT_DOUBLE_EQ(utils::toDouble("1.2e-3").value(), 0.0012);
    EXPECT_DOUBLE_EQ(utils::toDouble(" \t\n123.45\r\f\v ").value(), 123.45); // With whitespace
}

TEST(StringConversionTest, ToDoubleInvalid) {
    EXPECT_TRUE(hasError(utils::toDouble("abc"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble(""), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble("   "), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble("12a.45"), utils::UtilsError::invalidArgument)); // Partial parse
}

TEST(StringConversionTest, ToDoubleOutOfRange) {
    std::string overflowStr = "1e+1000";
    EXPECT_TRUE(hasError(utils::toDouble(overflowStr), utils::UtilsError::outOfRange));

    std::string underflowStr = "-1e+1000";
    EXPECT_TRUE(hasError(utils::toDouble(underflowStr), utils::UtilsError::outOfRange));
    EXPECT_TRUE(hasError(utils::toDouble("1e-1000"), utils::UtilsError::outOfRange));
}

TEST(StringConversionTest, ToDoubleSpecialValues) {
    // Implementation explicitly rejects non-finite values after std::from_chars
    // So "inf", "nan", etc. should return invalidArgument.
    
    // Test for infinity
    EXPECT_TRUE(hasError(utils::toDouble("inf"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble("+inf"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble("-inf"), utils::UtilsError::invalidArgument));

    // Test for NaN
    EXPECT_TRUE(hasError(utils::toDouble("nan"), utils::UtilsError::invalidArgument));
    EXPECT_TRUE(hasError(utils::toDouble("NaN"), utils::UtilsError::invalidArgument));
}

// A program that uses the library may set any locale of the C library.
class NumericLocaleTest : public testing::Test {
protected:
    std::string previous = std::setlocale(LC_NUMERIC, nullptr);

    void TearDown() override { std::setlocale(LC_NUMERIC, previous.c_str()); }
};

TEST_F(NumericLocaleTest, ToDoubleReadsAPointUnderCommaLocale) {
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") == nullptr && std::setlocale(LC_NUMERIC, "fr_FR.UTF-8") == nullptr &&
        std::setlocale(LC_NUMERIC, "tr_TR.UTF-8") == nullptr) {
        GTEST_SKIP() << "No locale with a decimal comma is installed";
    }
    EXPECT_EQ(utils::toDouble("0.52"), 0.52);
}

} // namespace
