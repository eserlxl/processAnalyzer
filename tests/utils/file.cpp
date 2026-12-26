// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/testing_framework.h"
#include <filesystem>
#include <fstream>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

// Helper function to generate a random string
inline std::string generateRandomString(size_t length) {
    const std::string characters = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    std::random_device rd;
    std::mt19937 generator(rd());
    std::uniform_int_distribution<> distribution(0, static_cast<int>(characters.size() - 1));
    std::string randomString;
    for (size_t i = 0; i < length; ++i) {
        randomString += characters[distribution(generator)];
    }
    return randomString;
}

constexpr size_t randomNameLen = 10;

namespace {
    const std::vector<std::byte> testData = {std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};
    const std::vector<std::byte> appendData = {std::byte{0x00}, std::byte{0xFF}};
}
        
// Test fixture for new API tests
class UtilsNewApiTest : public TempDirTest {
};

// --- File-related Error Handling Tests ---
TEST_F(UtilsNewApiTest, ReadBinaryFileErrorHandling) {
    // Non-existent file
    auto nonExistentFile = testDir / "non_existent.bin";
    auto result = utils::readBinaryFile(nonExistentFile);
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    // Path is a directory
    auto resultDir = utils::readBinaryFile(testDir);
    ASSERT_FALSE(resultDir.has_value());
    EXPECT_EQ(resultDir.error(), std::make_error_code(std::errc::is_a_directory));
    
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    // Permission denied (assuming we can make a file unreadable)
    fs::path unreadableFile = testDir / "unreadable.bin";
    std::ofstream(unreadableFile) << "secret";
    fs::permissions(unreadableFile, fs::perms::none, fs::perm_options::replace);
    
    auto resultUnreadable = utils::readBinaryFile(unreadableFile);

    // Restore permissions for cleanup
    fs::permissions(unreadableFile, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::add);

    ASSERT_FALSE(resultUnreadable.has_value());
    EXPECT_EQ(resultUnreadable.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}
        
TEST_F(UtilsNewApiTest, WriteFunctionsFileTooLarge) {
    const fs::path testFilePath = testDir / "large_file_test.bin";
    constexpr size_t dummyContentSize = 100;
    constexpr std::byte dummyByteValue{0xAA};
    std::vector<std::byte> dummyContent(dummyContentSize, dummyByteValue); // Small content

    // --- Test `writeTextFile` ---
    // If std::streamsize is 64-bit, this won't trigger fileTooLarge, but we verify other errors.
    auto resultWb = utils::writeTextFile(testFilePath, std::string_view(reinterpret_cast<const char*>(dummyContent.data()), dummyContent.size()));
    ASSERT_TRUE(resultWb.has_value()); // Should succeed with small content

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    // Simulate permission denied for write operations
    fs::path noWriteDir = testDir / "no_write";
    fs::create_directory(noWriteDir);
    fs::permissions(noWriteDir, fs::perms::owner_read, fs::perm_options::replace);

    fs::path noWriteFile = noWriteDir / "file.txt";
    auto writeResultPerm = utils::writeTextFile(noWriteFile, "test");

    // Restore permissions for cleanup
    fs::permissions(noWriteDir, fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec, fs::perm_options::replace);

    ASSERT_FALSE(writeResultPerm.has_value());
    EXPECT_EQ(writeResultPerm.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

TEST_F(UtilsNewApiTest, CreateTemporaryDirectoryValidation) {
    // Test createTemporaryFile when a race condition creates a file with the same name before it tries
    // This is hard to perfectly simulate a race, but we can pre-create it.
    auto preExistingTempFile = fs::temp_directory_path() / ("test_prefix_" + generateRandomString(randomNameLen) + ".tmp");
    std::ofstream(preExistingTempFile) << "pre-existing";

    auto tempFileResult = utils::createTemporaryFile("test_prefix_", ".tmp");
    fs::remove(preExistingTempFile); // Cleanup
    ASSERT_TRUE(tempFileResult.has_value()); // Should find another name, or overwrite if exists() returns false due to error
    EXPECT_NE(tempFileResult.value(), preExistingTempFile); // Should be a different path

    fs::remove(tempFileResult.value()); // Cleanup
}

TEST_F(UtilsNewApiTest, ReadWriteTextFileErrorHandling) {
    // Test with non-existent file
    auto nonExistentFile = testDir / "non_existent_text.txt";
    auto resultRead = utils::readTextFile(nonExistentFile);
    ASSERT_FALSE(resultRead.has_value());
    EXPECT_EQ(resultRead.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    // Test write with permission denied
    fs::path noWriteDir = testDir / "no_write_text_dir";
    fs::create_directory(noWriteDir);
    fs::permissions(noWriteDir, fs::perms::owner_read, fs::perm_options::replace);

    fs::path noWriteFile = noWriteDir / "output.txt";
    auto resultWrite = utils::writeTextFile(noWriteFile, "hello");

    // Restore permissions for cleanup
    fs::permissions(noWriteDir, fs::perms::owner_read | fs::perms::owner_write | fs::perms::owner_exec, fs::perm_options::replace);

    ASSERT_FALSE(resultWrite.has_value());
    EXPECT_EQ(resultWrite.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

// --------------------------------------------------------------------------
// New Tests for Missing Implementations (File Specific)
// --------------------------------------------------------------------------

TEST_F(UtilsNewApiTest, ReadWriteBinaryFile) {
    auto binaryFile = testDir / "binary.dat";
    std::vector<std::byte> data = testData;

    // Write
    auto writeResult = utils::writeTextFile(binaryFile, std::string_view(reinterpret_cast<const char*>(data.data()), data.size()));
    ASSERT_TRUE(writeResult.has_value());
    ASSERT_TRUE(fs::exists(binaryFile));
    EXPECT_EQ(fs::file_size(binaryFile), 4);

    // Read
    auto readResult = utils::readBinaryFile(binaryFile);
    ASSERT_TRUE(readResult.has_value());
    EXPECT_EQ(readResult.value(), data);
}

TEST_F(UtilsNewApiTest, TemporaryFiles) {
    auto tempFile = utils::createTemporaryFile("test_prefix_", ".tmp");
    ASSERT_TRUE(tempFile.has_value());
    EXPECT_TRUE(fs::exists(tempFile.value()));
    EXPECT_TRUE(fs::is_regular_file(tempFile.value()));

    auto tempFile2 = utils::createTemporaryFile("test_prefix_", ".tmp");
    ASSERT_TRUE(tempFile2.has_value());
    EXPECT_NE(tempFile.value(), tempFile2.value());
    
    std::string filename = tempFile.value().filename().string();
    EXPECT_TRUE(filename.find("test_prefix_") == 0);
    EXPECT_TRUE(filename.find(".tmp") != std::string::npos);

    auto tempDir = utils::createTemporaryDirectory("test_dir_");
    ASSERT_TRUE(tempDir.has_value());
    EXPECT_TRUE(fs::exists(tempDir.value()));
    EXPECT_TRUE(fs::is_directory(tempDir.value()));
    
    std::string dirname = tempDir.value().filename().string();
    EXPECT_TRUE(dirname.find("test_dir_") == 0);

    // Cleanup
    fs::remove(tempFile.value());
    fs::remove(tempFile2.value());
    fs::remove_all(tempDir.value());
}

class FileResultTest : public TempDirTest {
};

TEST_F(FileResultTest, WriteTextFileToDevFullFailsWithNoSpace) {
    const fs::path devFull{"/dev/full"};
    if (!fs::exists(devFull)) {
        GTEST_SKIP() << "/dev/full is not available";
    }

    auto result = utils::writeTextFile(devFull, "short write");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), std::make_error_code(std::errc::no_space_on_device));
}

TEST_F(FileResultTest, AppendToFileToDevFullFailsWithNoSpace) {
    const fs::path devFull{"/dev/full"};
    if (!fs::exists(devFull)) {
        GTEST_SKIP() << "/dev/full is not available";
    }

    auto result = utils::appendToFile(devFull, "short append");
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error(), std::make_error_code(std::errc::no_space_on_device));
}

TEST_F(FileResultTest, ReadDeniedFileReturnsPermissionDenied) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    const fs::path deniedFile = testDir / "mode_000.txt";
    ASSERT_TRUE(utils::writeTextFile(deniedFile, "secret").has_value());
    fs::permissions(deniedFile, fs::perms::none, fs::perm_options::replace);

    auto textResult = utils::readTextFile(deniedFile);
    auto binaryResult = utils::readBinaryFile(deniedFile);

    fs::permissions(deniedFile, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace);

    ASSERT_FALSE(textResult.has_value());
    EXPECT_EQ(textResult.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
    EXPECT_EQ(textResult.error(), std::errc::permission_denied);

    ASSERT_FALSE(binaryResult.has_value());
    EXPECT_EQ(binaryResult.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
    EXPECT_EQ(binaryResult.error(), std::errc::permission_denied);
}

TEST_F(FileResultTest, ReadBinaryFileReadsProcPseudoFile) {
    const fs::path procStatus{"/proc/self/status"};
    if (!fs::exists(procStatus)) {
        GTEST_SKIP() << "/proc/self/status is not available";
    }

    auto result = utils::readBinaryFile(procStatus);
    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result.value().empty());

    const std::string_view text(reinterpret_cast<const char*>(result.value().data()), result.value().size());
    EXPECT_NE(text.find("Name:"), std::string_view::npos);
    EXPECT_NE(text.find("Pid:"), std::string_view::npos);
}

TEST_F(FileResultTest, EmbeddedNulPathIsRejected) {
    const fs::path prefixFile = testDir / "report";
    const std::string originalContent = "keep intact";
    ASSERT_TRUE(utils::writeTextFile(prefixFile, originalContent).has_value());

    std::string rawWithNul = prefixFile.native();
    rawWithNul.push_back('\0');
    rawWithNul.append(".old");
    const fs::path badPath(rawWithNul);

    auto writeRes = utils::writeTextFile(badPath, "clobbered");
    ASSERT_FALSE(writeRes.has_value());
    EXPECT_EQ(writeRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto appendRes = utils::appendToFile(badPath, "extra");
    ASSERT_FALSE(appendRes.has_value());
    EXPECT_EQ(appendRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto readTextRes = utils::readTextFile(badPath);
    ASSERT_FALSE(readTextRes.has_value());
    EXPECT_EQ(readTextRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto readBinRes = utils::readBinaryFile(badPath);
    ASSERT_FALSE(readBinRes.has_value());
    EXPECT_EQ(readBinRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto verifyRes = utils::readTextFile(prefixFile);
    ASSERT_TRUE(verifyRes.has_value());
    EXPECT_EQ(verifyRes.value(), originalContent);
}

TEST_F(FileResultTest, ReadThroughRegularFileReturnsFileNotFound) {
    const fs::path regularFile = testDir / "regular.txt";
    ASSERT_TRUE(utils::writeTextFile(regularFile, "data").has_value());

    const fs::path invalidChild = regularFile / "child";
    auto textRes = utils::readTextFile(invalidChild);
    ASSERT_FALSE(textRes.has_value());
    EXPECT_EQ(textRes.error(), utils::make_error_code(utils::UtilsError::fileNotFound));

    auto binRes = utils::readBinaryFile(invalidChild);
    ASSERT_FALSE(binRes.has_value());
    EXPECT_EQ(binRes.error(), utils::make_error_code(utils::UtilsError::fileNotFound));
}

TEST_F(FileResultTest, ReadWriteMultiChunkPreservesExactBytes) {
    constexpr size_t payloadSize = 20000;
    constexpr size_t byteModulus = 256;
    std::string payload;
    payload.reserve(payloadSize);
    for (size_t i = 0; i < payloadSize; ++i) {
        payload.push_back(static_cast<char>(i % byteModulus));
    }

    const fs::path filePath = testDir / "multi_chunk.bin";
    ASSERT_TRUE(utils::writeTextFile(filePath, payload).has_value());

    auto textRes = utils::readTextFile(filePath);
    ASSERT_TRUE(textRes.has_value());
    EXPECT_EQ(textRes.value(), payload);

    auto binRes = utils::readBinaryFile(filePath);
    ASSERT_TRUE(binRes.has_value());
    ASSERT_EQ(binRes.value().size(), payload.size());
    const std::string_view binView(reinterpret_cast<const char*>(binRes.value().data()), binRes.value().size());
    EXPECT_EQ(binView, payload);
}
