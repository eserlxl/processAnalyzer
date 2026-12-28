// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/testing_framework.h"
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <system_error>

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

    fs::path createTestDir(const std::string& dirname) {
        fs::path dirPath = testDir / dirname;
        std::error_code ec;
        if (!fs::create_directories(dirPath, ec) && !fs::is_directory(dirPath)) {
            throw std::runtime_error("Failed to create test directory: " + dirPath.string());
        }
        return dirPath;
    }
};

TEST_F(UtilsTest, CoreHeaderProvidesPathAndTimeFunctions) {
    EXPECT_EQ(utils::getFileName("logs/run.txt"), "run.txt");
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

TEST_F(UtilsTest, WriteFile) {
    std::string content = "Write test content.";
    fs::path filePath = testDir / "write_test.txt";

    auto result = utils::writeTextFile(filePath, content);
    ASSERT_TRUE(result.has_value());

    auto readResult = utils::readTextFile(filePath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), content);
}

TEST_F(UtilsTest, WriteFileExistingDirectory) {
    // Attempting to write a file where a directory exists should fail
    fs::path dirPath = createTestDir("subdir");
    auto result = utils::writeTextFile(dirPath, "content");
    ASSERT_FALSE(result.has_value());
    // The exact error code depends on OS/implementation, but it should fail
}

TEST_F(UtilsTest, AppendToFile) {
    std::string content1 = "First line.\n";
    std::string content2 = "Second line.";
    auto filePath = createTestFile("append.txt", content1);

    auto result = utils::appendToFile(filePath, content2);
    ASSERT_TRUE(result.has_value());

    auto readResult = utils::readTextFile(filePath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), content1 + content2);
}

TEST_F(UtilsTest, AppendToNonExistentFile) {
    // Should create the file if it doesn't exist (std::ios::app behavior)
    fs::path filePath = testDir / "append_new.txt";
    std::string content = "New content";
    
    auto result = utils::appendToFile(filePath, content);
    ASSERT_TRUE(result.has_value());
    
    auto readResult = utils::readTextFile(filePath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), content);
}
