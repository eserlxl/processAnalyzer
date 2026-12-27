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
#include <vector>

namespace fs = std::filesystem;

// Helper for tests
utils::Result<std::vector<std::string>> readLines(const fs::path& path) {
    auto contentResult = utils::readTextFile(path);
    if (!contentResult.has_value()) {
        return std::unexpected(contentResult.error());
    }
    const std::string& content = contentResult.value();
    if (content.empty()) {
        return std::vector<std::string>{};
    }
    auto lines = utils::split(content, '\n', false);
    if (!lines.empty() && lines.back().empty()) {
        lines.pop_back();
    }
    return lines;
}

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

TEST_F(UtilsTest, ReadLines) {
    std::string content = "line 1\nline 2\nline 3\n";
    auto filePath = createTestFile("lines.txt", content);

    auto result = readLines(filePath);
    ASSERT_TRUE(result.has_value());
    std::vector<std::string> expected = {"line 1", "line 2", "line 3"};
    EXPECT_EQ(result.value(), expected);
}

TEST_F(UtilsTest, ReadLinesEmptyFile) {
    auto filePath = createTestFile("lines_empty.txt", "");
    auto result = readLines(filePath);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

// --- Directory Operations Tests ---

TEST_F(UtilsTest, RemoveDirectory) {
    auto dirPath = createTestDir("remove_dir");
    createTestFile("remove_dir/file.txt", "content");
    
    // Non-recursive remove of non-empty dir should fail
    auto resultFail = utils::remove(dirPath, false);
    ASSERT_FALSE(resultFail.has_value());
    
    // Recursive remove
    auto resultSuccess = utils::remove(dirPath, true);
    ASSERT_TRUE(resultSuccess.has_value());
    EXPECT_FALSE(fs::exists(dirPath));
}

TEST_F(UtilsTest, ListDirectoryEmpty) {
    auto dirPath = createTestDir("empty_dir");
    auto result = utils::listDirectory(dirPath);
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result.value().empty());
}

TEST_F(UtilsTest, CopyFileOverwrite) {
    std::string content1 = "original";
    std::string content2 = "new";
    auto srcPath = createTestFile("src_new.txt", content2);
    auto destPath = createTestFile("dest_old.txt", content1);

    auto result = utils::copyFile(srcPath, destPath);
    ASSERT_TRUE(result.has_value());
    
    auto readResult = utils::readTextFile(destPath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), content2);
}

TEST_F(UtilsTest, MoveFileOverwrite) {
    std::string content1 = "original";
    std::string content2 = "new";
    auto srcPath = createTestFile("move_src_new.txt", content2);
    auto destPath = createTestFile("move_dest_old.txt", content1);

    auto result = utils::moveFile(srcPath, destPath);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(fs::exists(srcPath));
    
    auto readResult = utils::readTextFile(destPath);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), content2);
}

TEST_F(UtilsTest, MoveFileCreatesDestinationParentDirectories) {
    std::string content = "move into nested destination";
    auto srcPath = createTestFile("move_nested_src.txt", content);
    auto destPath = testDir / "nested" / "deep" / "dest.txt";

    auto result = utils::moveFile(srcPath, destPath);
    ASSERT_TRUE(result.has_value());
    EXPECT_FALSE(fs::exists(srcPath));
    EXPECT_TRUE(fs::exists(destPath));
}

// --- Check Tests ---

TEST_F(UtilsTest, Exists) {
    auto filePath = createTestFile("exists.txt", "temp");
    EXPECT_TRUE(utils::exists(filePath).value());
    fs::remove(filePath);
    EXPECT_FALSE(utils::exists(filePath).value());
}

TEST_F(UtilsTest, IsFile) {
    auto filePath = createTestFile("isfile.txt", "temp");
    EXPECT_TRUE(utils::isFile(filePath).value());
    
    auto dirPath = createTestDir("isdir");
    EXPECT_FALSE(utils::isFile(dirPath).value());
}

// --- System Tests ---

TEST_F(UtilsTest, ExecuteCommandFailure) {
    auto resultFail = utils::executeCommand("echo failed >&2; exit 7");
    ASSERT_TRUE(resultFail.has_value());
    EXPECT_EQ(resultFail.value().exitCode, 7);
    // Stderr should contain error message
    EXPECT_FALSE(resultFail.value().stderrStr.empty());
}

TEST_F(UtilsTest, ExecuteCommandRedirects) {
    // Test that redirects in the command string work (implied by popen/shell execution)
    // We try to echo to stdout and stderr
    std::string cmd = "echo stdout_msg; echo stderr_msg >&2";
    auto result = utils::executeCommand(cmd);
    
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_TRUE(utils::contains(result.value().stdoutStr, "stdout_msg"));
    EXPECT_TRUE(utils::contains(result.value().stderrStr, "stderr_msg"));
}

TEST_F(UtilsTest, ExecuteCommandLargeOutput) {
    // Generate large output
    std::string cmd = "yes '0123456789' | head -c 100000"; 
    auto result = utils::executeCommand(cmd);
    
    ASSERT_TRUE(result.has_value());
    EXPECT_EQ(result.value().exitCode, 0);
    EXPECT_GE(result.value().stdoutStr.size(), 100000);
}
