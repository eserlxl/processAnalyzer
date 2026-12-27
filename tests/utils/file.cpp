// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <unistd.h>
#include <vector>

namespace fs = std::filesystem;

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
    const ScopedPermissionsGuard guard(unreadableFile, fs::perms::none);

    auto resultUnreadable = utils::readBinaryFile(unreadableFile);

    ASSERT_FALSE(resultUnreadable.has_value());
    EXPECT_EQ(resultUnreadable.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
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
    const ScopedPermissionsGuard guard(noWriteDir, fs::perms::owner_read);

    fs::path noWriteFile = noWriteDir / "output.txt";
    auto resultWrite = utils::writeTextFile(noWriteFile, "hello");

    ASSERT_FALSE(resultWrite.has_value());
    EXPECT_EQ(resultWrite.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
}

// --------------------------------------------------------------------------
// New Tests for Missing Implementations (File Specific)
// --------------------------------------------------------------------------

TEST_F(UtilsNewApiTest, ReadWriteBinaryFile) {
    auto binaryFile = testDir / "binary.dat";
    const std::vector<std::byte> data{std::byte{0xDE}, std::byte{0xAD}, std::byte{0xBE}, std::byte{0xEF}};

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
    EXPECT_TRUE(filename.contains(".tmp"));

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
    const ScopedPermissionsGuard guard(deniedFile, fs::perms::none);

    auto textResult = utils::readTextFile(deniedFile);
    auto binaryResult = utils::readBinaryFile(deniedFile);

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

    ASSERT_TRUE(utils::appendToFile(filePath, payload).has_value());
    EXPECT_EQ(utils::readTextFile(filePath), payload + payload);

    for (const auto* replacement : {"short", ""}) {
        ASSERT_TRUE(utils::writeTextFile(filePath, replacement).has_value());
        EXPECT_EQ(utils::readTextFile(filePath), replacement);
    }
}

TEST_F(FileResultTest, LargeFilesFitInMemoryOnce) {
    constexpr size_t size = 5'000'000;
    ASSERT_TRUE(utils::writeTextFile(testDir / "large", std::string(size, 'x')));
    const auto bytes = utils::readBinaryFile(testDir / "large");
    const auto text = utils::readTextFile(testDir / "large");
    ASSERT_TRUE(bytes.has_value() && text.has_value());
    EXPECT_EQ(bytes->size(), size);
    EXPECT_EQ(text->size(), size);
    for (const auto capacity : {bytes->capacity(), text->capacity()}) {
        // A log can get longer while it is read.
        EXPECT_GT(capacity, size + 4096);
        EXPECT_LT(capacity, size + (size / 4));
    }
}

TEST_F(FileResultTest, ScopedFdCloseLeavesReusedDescriptorOpen) {
    const int number = ::dup(STDERR_FILENO);
    ASSERT_GE(number, 0);
    {
        utils::ScopedFd fd(number);
        ASSERT_EQ(fd.close(), 0);
        EXPECT_EQ(fd.get(), -1);
        EXPECT_EQ(::fcntl(number, F_GETFD), -1);

        ASSERT_EQ(::dup2(STDERR_FILENO, number), number);
        EXPECT_EQ(fd.close(), 0);
        EXPECT_NE(::fcntl(number, F_GETFD), -1);
    }
    EXPECT_EQ(::close(number), 0);
}
