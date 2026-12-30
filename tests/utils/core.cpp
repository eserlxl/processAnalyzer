// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/testing_framework.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

using namespace process_analyzer;

namespace fs = std::filesystem;

class UtilsTest : public TempDirTest {
protected:
    fs::path createTestFile(const std::string& filename, const std::string& content) {
        fs::path filePath = testDir / filename;
        std::ofstream ofs(filePath, std::ios::binary);
        if (!ofs.is_open()) {
            throw std::runtime_error("Failed to create test file: " + filePath.string());
        }
        ofs << content;
        return filePath;
    }
};

TEST_F(UtilsTest, CoreHeaderProvidesPathStringAndTimeFunctions) {
    EXPECT_FALSE(utils::hasEmbeddedNul("logs/run.txt"));
    EXPECT_EQ(utils::split("a,b", ',').size(), 2U);
    EXPECT_EQ(utils::formatElapsedTime(1), "1s");
}

// --- File I/O Tests ---

TEST_F(UtilsTest, ReadFileExisting) {
    std::string content = "Hello, world!\nThis is a test file.";
    auto filePath = createTestFile("read_test.txt", content);

    auto result = utils::readTextFile(filePath);
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value(), content);
}

TEST_F(UtilsTest, ReadFileEmpty) {
    auto filePath = createTestFile("empty.txt", "");
    auto result = utils::readTextFile(filePath);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}
