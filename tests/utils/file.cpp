// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Eser KUBALI

#include "gtest/gtest.h"
#include "utils/core.h"
#include "utils/scoped_fd.h"
#include "utils/testing_framework.h"
#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <sys/syscall.h>
#include <system_error>
#include <unistd.h>

using namespace process_analyzer;

namespace fs = std::filesystem;

namespace {

void writeFixtureFile(const fs::path& path, std::string_view content) {
    std::ofstream file(path, std::ios::binary);
    ASSERT_TRUE(file.is_open()) << path;
    file.write(content.data(), static_cast<std::streamsize>(content.size()));
    file.close();
    ASSERT_TRUE(file.good()) << path;
}

} // namespace

// Test fixture for new API tests
class UtilsNewApiTest : public TempDirTest {
};

// --- File-related Error Handling Tests ---
TEST_F(UtilsNewApiTest, ReadTextFileErrorHandling) {
    auto nonExistentFile = testDir / "non_existent_text.txt";
    auto resultRead = utils::readTextFile(nonExistentFile);
    ASSERT_FALSE(resultRead.has_value());
    EXPECT_EQ(resultRead.error(), utils::make_error_code(utils::UtilsError::fileNotFound));
}

class FileResultTest : public TempDirTest {
};

TEST_F(FileResultTest, ReadsSmallAndEmptyFiles) {
    for (const std::string text : {"Hello, world!\nThis is a test file.", ""}) {
        const fs::path file = testDir / "small.txt";
        writeFixtureFile(file, text);
        EXPECT_EQ(utils::readTextFile(file).value_or("an error"), text);
    }
}

TEST_F(FileResultTest, ReadDeniedFileReturnsPermissionDenied) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "Permission checks are bypassed when running as root";
    }

    const fs::path deniedFile = testDir / "mode_000.txt";
    writeFixtureFile(deniedFile, "secret");
    const ScopedPermissionsGuard guard(deniedFile, fs::perms::none);

    auto textResult = utils::readTextFile(deniedFile);

    ASSERT_FALSE(textResult.has_value());
    EXPECT_EQ(textResult.error(), utils::make_error_code(utils::UtilsError::permissionDenied));
    EXPECT_EQ(textResult.error(), std::errc::permission_denied);
}

TEST_F(FileResultTest, ForbiddenReadReturnsPermissionDenied) {
    if (!canRefuseSystemCalls()) GTEST_SKIP() << "No system call filter can be installed.";
    const fs::path file = testDir / "forbidden.txt";
    writeFixtureFile(file, "secret");
    EXPECT_EXIT({
        if (!refuseSystemCalls({SYS_openat}, EPERM)) ::_exit(2);
        const auto result = utils::readTextFile(file);
        ::_exit(!result && result.error() == std::errc::permission_denied ? EXIT_SUCCESS : EXIT_FAILURE);
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(FileResultTest, ReadsThroughDescriptorZeroAndClosesIt) {
    const fs::path file = testDir / "report.txt";
    writeFixtureFile(file, "sample");
    EXPECT_EXIT({
        ::close(STDIN_FILENO);
        EXPECT_EQ(utils::readTextFile(file).value_or("an error"), "sample");
        EXPECT_EQ(::fcntl(STDIN_FILENO, F_GETFD), -1) << "The descriptor is still open";
        exitWithAssertions();
    }, testing::ExitedWithCode(EXIT_SUCCESS), "");
}

TEST_F(FileResultTest, EmbeddedNulPathIsRejected) {
    const fs::path prefixFile = testDir / "report";
    const std::string originalContent = "keep intact";
    writeFixtureFile(prefixFile, originalContent);

    std::string rawWithNul = prefixFile.native();
    rawWithNul.push_back('\0');
    rawWithNul.append(".old");
    const fs::path badPath(rawWithNul);

    auto readTextRes = utils::readTextFile(badPath);
    ASSERT_FALSE(readTextRes.has_value());
    EXPECT_EQ(readTextRes.error(), utils::make_error_code(utils::UtilsError::invalidArgument));

    auto verifyRes = utils::readTextFile(prefixFile);
    ASSERT_TRUE(verifyRes.has_value());
    EXPECT_EQ(verifyRes.value(), originalContent);
}

TEST_F(FileResultTest, ReadThroughRegularFileReturnsNotADirectory) {
    const fs::path regularFile = testDir / "regular.txt";
    writeFixtureFile(regularFile, "data");

    const fs::path invalidChild = regularFile / "child";
    auto textRes = utils::readTextFile(invalidChild);
    ASSERT_FALSE(textRes.has_value());
    EXPECT_EQ(textRes.error(), utils::UtilsError::notADirectory);

    utils::ScopedFd fd(::open(regularFile.c_str(), O_RDONLY | O_CLOEXEC));
    ASSERT_GE(fd.get(), 0);
    auto at = utils::readTextFileAt(fd.get(), "child");
    ASSERT_FALSE(at);
    EXPECT_EQ(at.error(), std::errc::not_a_directory);
}

TEST_F(FileResultTest, ReadMultiChunkPreservesExactBytes) {
    constexpr size_t payloadSize = 20000;
    constexpr size_t byteModulus = 257; // All bytes occur, and each block has another text.
    std::string payload;
    payload.reserve(payloadSize);
    for (size_t i = 0; i < payloadSize; ++i) {
        payload.push_back(static_cast<char>(i % byteModulus));
    }

    const fs::path filePath = testDir / "multi_chunk.bin";
    writeFixtureFile(filePath, payload);

    auto textRes = utils::readTextFile(filePath);
    ASSERT_TRUE(textRes.has_value());
    EXPECT_EQ(textRes.value(), payload);
}

TEST_F(FileResultTest, StopsAtALimitWithinABlock) {
    constexpr size_t limit = 10'000;
    writeFixtureFile(testDir / "long", std::string(limit, 'a') + "b");
    const auto text = utils::readTextFileAt(AT_FDCWD, testDir / "long", limit);
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(*text, std::string(limit, 'a'));
}

TEST_F(FileResultTest, LimitsReservationForLargeFiles) {
    constexpr size_t limit = size_t{128} * 1024;
    constexpr size_t fileSize = size_t{1024} * 1024;
    writeFixtureFile(testDir / "large", std::string(fileSize, 'x'));
    const auto text = utils::readTextFileAt(AT_FDCWD, testDir / "large", limit);
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->size(), limit);
    EXPECT_LE(text->capacity(), limit);
}

TEST_F(FileResultTest, LargeFilesFitInMemoryOnce) {
    constexpr size_t size = 5'000'000;
    writeFixtureFile(testDir / "large", std::string(size, 'x'));
    const auto text = utils::readTextFile(testDir / "large");
    ASSERT_TRUE(text.has_value());
    EXPECT_EQ(text->size(), size);
    // A log can get longer while it is read.
    EXPECT_GT(text->capacity(), size + 4096);
    EXPECT_LT(text->capacity(), size + (size / 4));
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
